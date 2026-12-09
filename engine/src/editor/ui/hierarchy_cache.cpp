#include "conjure/editor/ui/hierarchy_cache.h"

#include "conjure/editor/persist_list.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/play_edit_log.h"

#include "conjure/core/string_utils.h"
#include "conjure/scene/hierarchy.h"

#include <algorithm>
#include <limits>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace conjure::editor::ui {

    namespace {
        [[nodiscard]] bool contains_case_insensitive(std::string_view text, std::string_view needle) noexcept {
            if (needle.empty()) {
                return true;
            }
            if (needle.size() > text.size()) {
                return false;
            }
            for (usize start = 0; start + needle.size() <= text.size(); ++start) {
                bool matches = true;
                for (usize index = 0; index < needle.size() && matches; ++index) {
                    matches = core::str::to_lower(text[start + index]) == core::str::to_lower(needle[index]);
                }
                if (matches) {
                    return true;
                }
            }
            return false;
        }

        /// <summary>
        /// A pin of a live entity as the rows read it: the entity's packed id and the pin itself (its scope, component
        /// and pointer, for what it keeps).
        /// </summary>
        struct live_pin {
            u64 entity = 0;
            const persist_entry *entry = nullptr;

            [[nodiscard]] bool whole() const noexcept {
                return entry != nullptr && entry->scope == persist_scope::ENTITY;
            }

            [[nodiscard]] bool children() const noexcept {
                return whole() && entry->children;
            }

            [[nodiscard]] bool operator<(const live_pin &other) const noexcept {
                return entity < other.entity;
            }
        };

        /// <summary>
        /// The pins of live entities, sorted by entity: one guid lookup per pin, not per row.
        /// </summary>
        void collect_pins(
          const scene::scene &target,
          std::span<const persist_entry> entries,
          std::vector<live_pin> &out
        ) {
            out.reserve(entries.size());
            for (const persist_entry &entry : entries) {
                const ecs::entity entity = target.find_guid(entry.entity);
                if (entity.is_null()) {
                    continue;
                }
                out.push_back(live_pin{entity.to_u64(), &entry});
            }
            std::stable_sort(out.begin(), out.end());
        }

        /// <summary>
        /// A place the edit log holds for a live entity: the entity's packed id and the logged edit.
        /// </summary>
        struct live_place {
            u64 entity = 0;
            const play_edit *edit = nullptr;

            [[nodiscard]] bool operator<(const live_place &other) const noexcept {
                return entity < other.entity;
            }
        };

        /// <summary>
        /// The logged places of live entities, sorted by entity: one guid lookup per place, not per row.
        /// </summary>
        void collect_places(
          const scene::scene &target,
          std::span<const play_edit> edits,
          std::vector<live_place> &out
        ) {
            out.reserve(edits.size());
            for (const play_edit &edit : edits) {
                const ecs::entity entity = target.find_guid(edit.entity);
                if (!entity.is_null()) {
                    out.push_back(live_place{entity.to_u64(), &edit});
                }
            }
            std::stable_sort(out.begin(), out.end());
        }

        /// <summary>
        /// True when one of the entity's own pins keeps the logged place (persist_covers).
        /// </summary>
        [[nodiscard]] bool kept_by(std::span<const live_pin> pins, const play_edit &edit) noexcept {
            for (const live_pin &pin : pins) {
                if (persist_covers(*pin.entry, edit.entity, edit.component, edit.pointer)) {
                    return true;
                }
            }
            return false;
        }

        /// <summary>
        /// The packed ids of the live entities the guids name, sorted and unique.
        /// </summary>
        void collect_live(const scene::scene &target, std::span<const core::uuid> guids, std::vector<u64> &out) {
            out.reserve(guids.size());
            for (const core::uuid &guid : guids) {
                const ecs::entity entity = target.find_guid(guid);
                if (!entity.is_null()) {
                    out.push_back(entity.to_u64());
                }
            }
            std::sort(out.begin(), out.end());
            out.erase(std::unique(out.begin(), out.end()), out.end());
        }

        [[nodiscard]] u32 clamp_to_u32(usize value) noexcept {
            return value > std::numeric_limits<u32>::max() ? std::numeric_limits<u32>::max() : static_cast<u32>(value);
        }

        void set_flag(hierarchy_row &row, hierarchy_row_flags flag, bool on) noexcept {
            if (on) {
                row.flags |= flag;
            } else {
                row.flags &= ~flag;
            }
        }
    }

    hierarchy_cache::hierarchy_cache() = default;
    hierarchy_cache::~hierarchy_cache() = default;

    bool hierarchy_cache::refresh_if_dirty(
      const scene::scene &target,
      const selection_set &selection,
      const play_controller *play
    ) {
        const u64 markerVersion = play != nullptr ? play->marker_version() : 0;
        const u64 placesVersion = play != nullptr ? play->edits().places_version() : 0;
        const bool same = mStructureVersion == target.structure_version() && mMarkerVersion == markerVersion &&
          mPlacesVersion == placesVersion;
        if (!mDirty && same) {
            return false;
        }
        rebuild(target, selection, play);
        return true;
    }

    void hierarchy_cache::set_filter(std::string_view filter) {
        // Compared before anything is copied: the panel hands its field's text over every frame.
        const std::string_view trimmed = core::str::trim(filter);
        if (trimmed == mFilter) {
            return;
        }
        mFilter.assign(trimmed);
        mDirty = true;
    }

    void hierarchy_cache::set_expanded(const scene::scene &target, ecs::entity entity, bool expanded) {
        if (entity.is_null()) {
            return;
        }
        const std::optional<core::uuid> guid = target.guid_of(entity);
        if (!guid.has_value()) {
            return;
        }
        if (expanded) {
            if (mExpanded.insert(*guid).second) {
                mDirty = true;
            }
            return;
        }
        if (mExpanded.erase(*guid) > 0) {
            mDirty = true;
        }
    }

    bool hierarchy_cache::is_expanded(const scene::scene &target, ecs::entity entity) const {
        if (entity.is_null()) {
            return false;
        }
        const std::optional<core::uuid> guid = target.guid_of(entity);
        return guid.has_value() && mExpanded.contains(*guid);
    }

    void hierarchy_cache::reveal(const scene::scene &target, ecs::entity entity) {
        ecs::entity parent = target.tree().parent_of(entity);
        while (!parent.is_null()) {
            set_expanded(target, parent, true);
            parent = target.tree().parent_of(parent);
        }
    }

    void hierarchy_cache::refresh_labels(
      const scene::scene &target,
      const selection_set &selection,
      usize first,
      usize last
    ) noexcept {
        const usize end = std::min(last, mRows.size());
        const ecs::component_id prefabInstance = target.ids().prefabInstance;
        for (usize index = first; index < end; ++index) {
            hierarchy_row &row = mRows[index];
            if (!target.contains(row.entity)) {
                continue;
            }
            row.nameId = target.name_of(row.entity);
            set_flag(row, hierarchy_row_flags::DISABLED, !target.is_enabled(row.entity));
            // prefab.create and prefab.unpack change what an entity is without a structural change.
            set_flag(row, hierarchy_row_flags::PREFAB_INSTANCE, target.world().has_raw(row.entity, prefabInstance));
            set_flag(row, hierarchy_row_flags::SELECTED, selection.contains(row.entity));
        }
    }

    std::optional<usize> hierarchy_cache::find_row(ecs::entity entity) const noexcept {
        if (entity.is_null()) {
            return std::nullopt;
        }
        for (usize index = 0; index < mRows.size(); ++index) {
            if (mRows[index].entity == entity) {
                return index;
            }
        }
        return std::nullopt;
    }

    void hierarchy_cache::rebuild(
      const scene::scene &target,
      const selection_set &selection,
      const play_controller *play
    ) {
        mRows.clear();
        mStructureVersion = target.structure_version();
        mMarkerVersion = play != nullptr ? play->marker_version() : 0;
        mPlacesVersion = play != nullptr ? play->edits().places_version() : 0;
        mDirty = false;
        ++mRebuilds;
        const bool filtering = !mFilter.empty();
        if (filtering) {
            compute_matches(target);
        }
        const scene::hierarchy &tree = target.tree();
        const ecs::component_id prefabInstance = target.ids().prefabInstance;
        std::vector<live_pin> pins = {};
        std::vector<u64> touched = {};
        std::vector<live_place> places = {};
        if (play != nullptr && !play->is_editing()) {
            collect_pins(target, play->persisted().entries(), pins);
            collect_live(target, play->touched_entities(), touched);
            collect_places(target, play->edits().edits(), places);
        }

        // Explicit stack of (entity, depth, parent row, kept by an ancestor's children pin): a pre-order walk without
        // recursion, children in sibling order.
        struct pending {
            ecs::entity entity = {};
            u32 parent = NO_HIERARCHY_PARENT;
            u16 depth = 0;
            bool kept = false;
        };
        std::vector<pending> stack = {};
        stack.reserve(64);
        const std::span<const scene::root_entry> roots = target.roots();
        for (usize index = roots.size(); index > 0; --index) {
            stack.push_back(pending{roots[index - 1].entity, NO_HIERARCHY_PARENT, 0, false});
        }
        while (!stack.empty()) {
            const pending current = stack.back();
            stack.pop_back();
            if (!target.contains(current.entity)) {
                continue;
            }
            if (filtering && !subtree_matches(current.entity)) {
                continue;
            }
            const std::span<const ecs::entity> children = tree.children_of(current.entity);
            hierarchy_row row = {};
            row.entity = current.entity;
            row.nameId = target.name_of(current.entity);
            row.depth = current.depth;
            row.parent = current.parent;
            row.children = clamp_to_u32(children.size());
            row.flags = hierarchy_row_flags::NONE;
            if (!children.empty()) {
                row.flags |= hierarchy_row_flags::HAS_CHILDREN;
            }
            // A filter shows every matching descendant, so filtered trees draw expanded. The guid lookup runs
            // only for rows with children.
            const bool expanded = filtering || (!children.empty() && is_expanded(target, current.entity));
            if (expanded && !children.empty()) {
                row.flags |= hierarchy_row_flags::EXPANDED;
            }
            set_flag(row, hierarchy_row_flags::SELECTED, selection.contains(current.entity));
            set_flag(row, hierarchy_row_flags::PREFAB_INSTANCE, target.world().has_raw(current.entity, prefabInstance));
            set_flag(row, hierarchy_row_flags::DISABLED, !target.is_enabled(current.entity));
            const u64 packed = current.entity.to_u64();
            const auto [firstPin, lastPin] = std::equal_range(pins.begin(), pins.end(), live_pin{packed, nullptr});
            for (auto pin = firstPin; pin != lastPin; ++pin) {
                row.flags |= hierarchy_row_flags::PINNED;
                if (pin->whole()) {
                    row.flags |= hierarchy_row_flags::PINNED_WHOLE;
                    if (pin->children()) {
                        row.flags |= hierarchy_row_flags::PINNED_WITH_CHILDREN;
                    }
                } else {
                    ++row.pins;
                }
            }
            // Kept whole by an ENTITY pin of its own or by an ancestor's children pin; its children are kept by this
            // row's children pin or by the one that keeps this row.
            const bool keptWhole = current.kept || has_flag(row.flags, hierarchy_row_flags::PINNED_WHOLE);
            const bool keepsChildren =
              current.kept || has_flag(row.flags, hierarchy_row_flags::PINNED_WITH_CHILDREN);
            if (std::binary_search(touched.begin(), touched.end(), packed)) {
                row.flags |= hierarchy_row_flags::TOUCHED;
                if (!keptWhole) {
                    // The dot: a logged change no pin keeps; with no logged change (forgotten past MAX_PLACES) only a
                    // whole pin can say the entity's changes are kept.
                    const std::span<const live_pin> own(firstPin, lastPin);
                    const auto [firstPlace, lastPlace] =
                      std::equal_range(places.begin(), places.end(), live_place{packed, nullptr});
                    bool unpinned = firstPlace == lastPlace;
                    for (auto place = firstPlace; place != lastPlace && !unpinned; ++place) {
                        unpinned = !kept_by(own, *place->edit);
                    }
                    set_flag(row, hierarchy_row_flags::UNPINNED_CHANGE, unpinned);
                }
            }
            const u32 rowIndex = clamp_to_u32(mRows.size());
            mRows.push_back(row);
            if (expanded) {
                const u16 childDepth = static_cast<u16>(std::min<u32>(current.depth + 1u, 0xFFFFu));
                for (usize index = children.size(); index > 0; --index) {
                    stack.push_back(pending{children[index - 1], rowIndex, childDepth, keepsChildren});
                }
            }
        }
    }

    void hierarchy_cache::compute_matches(const scene::scene &target) {
        mMatches.clear();
        const scene::hierarchy &tree = target.tree();
        // Post-order: an entity matches when its name does or any child does.
        struct pending {
            ecs::entity entity = {};
            bool expanded = false;
        };
        std::vector<pending> stack = {};
        for (const scene::root_entry &root : target.roots()) {
            stack.push_back(pending{root.entity, false});
        }
        while (!stack.empty()) {
            pending &current = stack.back();
            if (!current.expanded) {
                current.expanded = true;
                const std::span<const ecs::entity> children = tree.children_of(current.entity);
                for (usize index = children.size(); index > 0; --index) {
                    stack.push_back(pending{children[index - 1], false});
                }
                continue;
            }
            const ecs::entity entity = current.entity;
            stack.pop_back();
            bool matches = contains_case_insensitive(target.name_of(entity).view(), mFilter);
            if (!matches) {
                for (const ecs::entity child : tree.children_of(entity)) {
                    if (child.index < mMatches.size() && mMatches.test(child.index)) {
                        matches = true;
                        break;
                    }
                }
            }
            if (matches) {
                if (entity.index >= mMatches.size()) {
                    mMatches.resize(static_cast<usize>(entity.index) + 1, false);
                }
                mMatches.set(entity.index);
            }
        }
    }

    bool hierarchy_cache::subtree_matches(ecs::entity entity) const {
        return entity.index < mMatches.size() && mMatches.test(entity.index);
    }
}
