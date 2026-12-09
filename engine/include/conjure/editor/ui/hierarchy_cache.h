#pragma once

#include "conjure/editor/selection_set.h"

#include "conjure/core/api.h"
#include "conjure/core/bit_vector.h"
#include "conjure/core/string_id.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"
#include "conjure/ecs/entity.h"
#include "conjure/scene/scene.h"

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

// The hierarchy panel's flat row list (docs/design/04_editor.md D11, 2.5): one pre-order walk per structural
// change, expansion state (by scene guid) and name filter, drawn with a list clipper so 10,000 entities cost
// O(visible rows). Each row knows its parent's row (where the tree's Left key goes) and its entity's child count.
// Names, enabled state, prefab-instance state and the selection, which change without a structural change, are
// refreshed for the visible rows only (refresh_labels), so no frame's work grows with the rows outside the view (04b
// 3.16.10: the hierarchy under 0.15 ms at any entity count). During play the rows also carry the play-mode markers
// (D16, 3.13): PINNED for an entity a pin names (with how many FIELD and COMPONENT pins, and whether an ENTITY pin
// keeps it whole), TOUCHED for one an editor command changed, and UNPINNED_CHANGE for a touched one with a logged
// change no pin keeps (persist_covers; an ancestor's children pin keeps its whole subtree). The rows are rebuilt when
// play_controller::marker_version() or the edit log's places_version() moves, never for a repeat of a place already
// logged, and the hierarchy never diffs the scene for them: a change the game made without a command marks nothing.

namespace conjure::editor {
    class play_controller;
}

namespace conjure::editor::ui {

    enum class hierarchy_row_flags : u16 {
        NONE = 0,
        HAS_CHILDREN = 1 << 0,
        EXPANDED = 1 << 1,
        SELECTED = 1 << 2,
        PREFAB_INSTANCE = 1 << 3,
        DISABLED = 1 << 4,
        PINNED = 1 << 5,                // a pin of the play session names the entity (D16)
        TOUCHED = 1 << 6,               // an editor command changed the entity during the play session
        PINNED_WHOLE = 1 << 7,          // an ENTITY pin names the entity: it is kept whole
        PINNED_WITH_CHILDREN = 1 << 8,  // an ENTITY pin keeps its children too
        UNPINNED_CHANGE = 1 << 9        // TOUCHED, and some logged change of the entity is kept by no pin (the dot)
    };
    CONJURE_ENUM_FLAGS(hierarchy_row_flags);

    /// <summary>
    /// The parent row of a row at the top of the tree: none.
    /// </summary>
    inline constexpr u32 NO_HIERARCHY_PARENT = ~static_cast<u32>(0);

    struct hierarchy_row {
        ecs::entity entity = {};
        core::string_id nameId = {};
        u32 parent = NO_HIERARCHY_PARENT;   // the row of the entity's parent (rows lie in pre-order)
        u32 children = 0;                   // the entity's children in the scene, shown or not
        u32 pins = 0;                       // FIELD and COMPONENT pins of the play session that name the entity
        u16 depth = 0;
        hierarchy_row_flags flags = hierarchy_row_flags::NONE;
    };

    static_assert(sizeof(hierarchy_row) <= 32, "hierarchy_row stays compact");

    class CONJURE_API hierarchy_cache {
        private:
            std::vector<hierarchy_row> mRows = {};
            std::unordered_set<core::uuid> mExpanded = {};  // by scene guid (D5): survives a play/stop restore
                                                            // and never leaks onto a recycled entity index
            core::bit_vector mMatches = {};                 // filter matches by entity index
            std::string mFilter = "";
            u64 mStructureVersion = 0;
            u64 mMarkerVersion = 0;                         // play_controller::marker_version() of the last rebuild
            u64 mPlacesVersion = 0;                         // play_edit_log::places_version() of the last rebuild
            u32 mRebuilds = 0;
            bool mDirty = true;

        public:
            hierarchy_cache();
            ~hierarchy_cache();

            hierarchy_cache(const hierarchy_cache &) = delete;
            hierarchy_cache &operator=(const hierarchy_cache &) = delete;

        public:
            /// <summary>
            /// Rebuilds when the scene's structure version, the expansion set, the filter or, with 'play', its
            /// marker_version() or its edit log's places_version() changed since the last call. With 'play' the rows
            /// of a play session carry PINNED, PINNED_WHOLE, PINNED_WITH_CHILDREN, the pin count, TOUCHED and
            /// UNPINNED_CHANGE; without it they never do. UNPINNED_CHANGE marks a TOUCHED row when some place the edit
            /// log holds for its entity is kept by none of its pins (persist_covers) and by no ENTITY pin with
            /// children on an ancestor, or when the log holds no place for it (forgotten past MAX_PLACES) and no ENTITY
            /// pin keeps it. The selection is read for SELECTED; a selection change alone needs no rebuild
            /// (refresh_labels). Returns true when a rebuild happened.
            /// </summary>
            bool refresh_if_dirty(
              const scene::scene &target,
              const selection_set &selection,
              const play_controller *play = nullptr
            );

            /// <summary>
            /// Forces a rebuild at the next refresh.
            /// </summary>
            void invalidate() noexcept {
                mDirty = true;
            }

            /// <summary>
            /// Case-insensitive substring filter on names; rows whose subtree holds a match are kept. Surrounding
            /// spaces are ignored; a filter equal to the current one changes nothing (and allocates nothing).
            /// </summary>
            void set_filter(std::string_view filter);

            [[nodiscard]] const std::string &filter() const noexcept {
                return mFilter;
            }

            /// <summary>
            /// Expands or collapses an entity's row. The state is keyed by the entity's guid, so it follows the
            /// entity through a snapshot restore and is never inherited by an entity that reuses the index. A
            /// null entity or one without a guid is ignored.
            /// </summary>
            void set_expanded(const scene::scene &target, ecs::entity entity, bool expanded);

            /// <summary>
            /// True when the entity's guid is marked expanded (false for a null entity).
            /// </summary>
            [[nodiscard]] bool is_expanded(const scene::scene &target, ecs::entity entity) const;

            /// <summary>
            /// Expands every ancestor of the entity so its row is visible.
            /// </summary>
            void reveal(const scene::scene &target, ecs::entity entity);

            /// <summary>
            /// Re-reads the names, the enabled state, the prefab-instance state and the selection of the rows already
            /// built in [first, last) (O(range), no rebuild): renames, enable toggles, prefab.create, prefab.unpack and
            /// a new selection do not change the structure version. Rows of entities that no longer exist are left as
            /// they are; 'last' is clamped to the row count.
            /// </summary>
            void refresh_labels(
              const scene::scene &target,
              const selection_set &selection,
              usize first,
              usize last
            ) noexcept;

            [[nodiscard]] std::span<const hierarchy_row> rows() const noexcept {
                return mRows;
            }

            /// <summary>
            /// The row of an entity, by a walk of the rows (O(rows): for a reveal, a range's anchor or a rename's first
            /// frame, never every frame); nullopt when no row shows it.
            /// </summary>
            [[nodiscard]] std::optional<usize> find_row(ecs::entity entity) const noexcept;

            [[nodiscard]] u32 rebuild_count() const noexcept {
                return mRebuilds;
            }

            [[nodiscard]] u64 structure_version() const noexcept {
                return mStructureVersion;
            }

        private:
            void rebuild(const scene::scene &target, const selection_set &selection, const play_controller *play);
            void compute_matches(const scene::scene &target);
            [[nodiscard]] bool subtree_matches(ecs::entity entity) const;
    };
}
