#pragma once

#include "conjure/scene/scene.h"

#include "conjure/core/api.h"
#include "conjure/core/json/document.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"
#include "conjure/ecs/component.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/entity.h"
#include "conjure/ecs/entity_archive.h"

#include <optional>
#include <string>
#include <vector>

// In-memory play/stop snapshots (docs/design/13_scene.md 2.5, 3.14): a typed entity_archive of every
// entity in hierarchy order (TRANSIENT columns excluded) plus the root order, root owners, settings, name
// and the structure version at capture (informational, not restored). No file form; restore clears the
// scene and instantiates with kept guids. A guid index built once per snapshot answers the by-guid queries
// of the editor's play-mode persist (04_editor.md 3.13): whether an entity existed before play, which
// components it had and each component as JSON, read the way the editor reads the live component.

namespace conjure::scene {

    /// <summary>
    /// One row of the guid index of a snapshot: an entry's guid and its archive index.
    /// </summary>
    struct snapshot_guid_entry {
        core::uuid guid = {};
        u32 entry = 0;
    };

    /// <summary>
    /// Everything needed to put a scene back the way it was. Move-only; owns its bytes.
    /// </summary>
    struct CONJURE_API scene_snapshot {
        ecs::entity_archive archive;                   // no default: bound to the registry in the constructor
        std::vector<u32> rootEntries = {};             // archive indices of the roots, in root order
        std::vector<scene_id> rootOwners = {};         // parallel to rootEntries
        // Capture order, including generations. Compare only in the source world before restore.
        // A hand-built snapshot has no source handles.
        std::vector<ecs::entity> originals = {};
        core::json::document settings = core::json::document::object();
        std::string name = {};
        // source.structure_version() at capture; informational: restore() does not rewind the counter (its
        // clear and instantiate bump it like any other structural change).
        u64 structureVersion = 0;
        // Every entry with a guid, sorted by guid: what the by-guid queries search. capture() builds it; a snapshot
        // assembled by hand calls index_guids() once its archive is complete.
        std::vector<snapshot_guid_entry> guidIndex = {};

        explicit scene_snapshot(const ecs::component_registry &registry) noexcept;
        ~scene_snapshot();

        scene_snapshot(const scene_snapshot &) = delete;
        scene_snapshot &operator=(const scene_snapshot &) = delete;
        scene_snapshot(scene_snapshot &&) noexcept = default;
        scene_snapshot &operator=(scene_snapshot &&) noexcept = default;

        /// <summary>
        /// Entities held by the snapshot.
        /// </summary>
        [[nodiscard]] u32 entity_count() const noexcept {
            return archive.entity_count();
        }

        /// <summary>
        /// Rebuilds guidIndex from the archive (one pass plus a sort). Entries without a guid, or with the null
        /// guid, are not indexed; when two entries share a guid the first in archive order wins.
        /// </summary>
        void index_guids();

        /// <summary>
        /// True when an entry of the snapshot carries the guid: the entity existed when the snapshot was taken.
        /// O(log n) through guidIndex.
        /// </summary>
        [[nodiscard]] bool contains(const core::uuid &guid) const noexcept;

        /// <summary>
        /// The archive index of the entry carrying the guid, or nullopt. O(log n) through guidIndex.
        /// </summary>
        [[nodiscard]] std::optional<u32> find_entry(const core::uuid &guid) const noexcept;

        /// <summary>
        /// The guid of an archive entry, or nullopt when the entry has none (or is out of range).
        /// </summary>
        [[nodiscard]] std::optional<core::uuid> entry_guid(u32 entry) const noexcept;

        /// <summary>
        /// The guids of the subtree the entry carrying the guid had in the snapshot: the entry first, then its
        /// descendants in archive order (entries without a guid left out). Empty for an unknown guid. O(n) over the
        /// archive's parent links.
        /// </summary>
        [[nodiscard]] std::vector<core::uuid> subtree_guids(const core::uuid &guid) const;

        /// <summary>
        /// True when the entry carrying the guid held the component when the snapshot was taken (a tag counts).
        /// False for an unknown guid and for TRANSIENT components, which a snapshot never holds.
        /// </summary>
        [[nodiscard]] bool has_component(const core::uuid &guid, ecs::component_id id) const noexcept;

        /// <summary>
        /// The component of the entry carrying the guid as JSON, in the form the editor reads the live component of
        /// 'live' (component_to_json plus the protocol's entity references), so a component the play session did
        /// not change reads equal to its live JSON, with two exceptions. What a serializer writes from outside the
        /// component's bytes is not in the copy: a running script's live JSON comes from its instance (its "started"
        /// and "created" flags, which the script component's copy drops, and every field of its class), the snapshot's
        /// from the component (the fields set before play). And a reflected reference to an entity destroyed since the
        /// capture reads as the entry's guid here and as null live. A reflected entity field that names a snapshot
        /// entry becomes that entry's guid string (null for a null reference or an entry without a guid); a reference
        /// outside the archive (a hand-built snapshot) becomes the guid of that entity in 'live', or null.
        /// A component whose serializer owns its JSON form (no reflection, a remapEntities hook: the script
        /// component) is copied, its references remapped through the hook to the entities of 'live' that carry the
        /// referenced entries' guids (NULL_ENTITY when none does), written with its serializer and destroyed again;
        /// that costs one guid lookup per snapshot entry. A tag is {}. GUID_NOT_FOUND for a guid the snapshot does
        /// not hold, UNKNOWN_COMPONENT for an id the registry does not know, COMPONENT_NOT_PRESENT when the entry
        /// lacks the component; the serializer's error otherwise.
        /// </summary>
        [[nodiscard]] core::result<core::json::document> component_json(
          const core::uuid &guid,
          ecs::component_id id,
          const scene &live
        ) const;
    };

    /// <summary>
    /// Captures every entity of the tree, the root order and owners, the settings and the name, and indexes the
    /// guids. BAD_FORMAT naming the entity when one carries a layer index of 32 or more, which restore would
    /// refuse only after clearing the scene.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<scene_snapshot> capture(const scene &source);

    /// <summary>
    /// Clears the scene and instantiates the snapshot with kept guids, restores settings, name, root
    /// order and owners and binds asset references. On failure the scene is left empty.
    /// </summary>
    [[nodiscard]] CONJURE_API core::result<void> restore(scene &target, const scene_snapshot &snapshot);
}
