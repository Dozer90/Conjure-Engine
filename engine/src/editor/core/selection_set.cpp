#include "conjure/editor/selection_set.h"

#include <algorithm>
#include <set>

namespace conjure::editor {

    selection_set::selection_set() = default;
    selection_set::~selection_set() = default;

    void selection_set::set(std::span<const core::uuid> guids) {
        mSceneSelected = false;
        std::vector<core::uuid> next = {};
        next.reserve(guids.size());
        core::uuid lastNamed = core::uuid::null();
        for (const core::uuid &guid : guids) {
            if (!guid.is_null()) {
                next.push_back(guid);
                lastNamed = guid;
            }
        }
        std::sort(next.begin(), next.end());
        next.erase(std::unique(next.begin(), next.end()), next.end());
        if (next == mGuids && lastNamed == mPrimary) {
            return;
        }
        mGuids = std::move(next);
        mPrimary = lastNamed;
        mByEntity.clear();
        mOnChanged.emit();
    }

    void selection_set::add(std::span<const core::uuid> guids) {
        bool changed = false;
        core::uuid lastNamed = core::uuid::null();
        for (const core::uuid &guid : guids) {
            if (guid.is_null()) {
                continue;
            }
            lastNamed = guid;
            const auto position = std::lower_bound(mGuids.begin(), mGuids.end(), guid);
            if (position != mGuids.end() && *position == guid) {
                continue;
            }
            mGuids.insert(position, guid);
            changed = true;
        }
        if (!lastNamed.is_null() && lastNamed != mPrimary) {
            mSceneSelected = false;
            mPrimary = lastNamed;
            changed = true;
        }
        if (changed) {
            mByEntity.clear();
            mOnChanged.emit();
        }
    }

    void selection_set::remove(std::span<const core::uuid> guids) {
        if (guids.empty() || mGuids.empty()) {
            return;
        }
        if (guids.size() == 1) {
            const auto position = std::lower_bound(mGuids.begin(), mGuids.end(), guids.front());
            if (position == mGuids.end() || *position != guids.front()) {
                return;
            }
            mGuids.erase(position);
        } else {
            // A publication can remove one selected part from every copy. Compact the sorted survivors once.
            const std::set<core::uuid> gone(guids.begin(), guids.end());
            if (std::erase_if(mGuids, [&](const core::uuid &guid) { return gone.contains(guid); }) == 0) {
                return;
            }
        }
        refresh_primary();
        mByEntity.clear();
        mOnChanged.emit();
    }

    void selection_set::select_scene() {
        clear();
        mSceneSelected = true;
    }

    void selection_set::clear() {
        mSceneSelected = false;
        if (mGuids.empty()) {
            return;
        }
        mGuids.clear();
        mPrimary = core::uuid::null();
        mByEntity.clear();
        mOnChanged.emit();
    }

    void selection_set::rebuild(const scene::scene &target) {
        mByEntity.clear();
        const usize dropped = std::erase_if(mGuids, [&](const core::uuid &guid) {
            const ecs::entity entity = target.find_guid(guid);
            if (entity.is_null() || !target.contains(entity)) {
                return true;
            }
            if (mByEntity.size() <= entity.index) {
                mByEntity.resize(static_cast<usize>(entity.index) + 1, false);
            }
            mByEntity.set(entity.index);
            return false;
        });
        if (dropped != 0) {
            refresh_primary();
            mOnChanged.emit();
        }
    }

    bool selection_set::contains(const core::uuid &guid) const noexcept {
        mLookups.fetch_add(1, std::memory_order_relaxed);
        return std::binary_search(mGuids.begin(), mGuids.end(), guid);
    }

    bool selection_set::contains(ecs::entity entity) const noexcept {
        mLookups.fetch_add(1, std::memory_order_relaxed);
        if (entity.is_null() || entity.index >= mByEntity.size()) {
            return false;
        }
        return mByEntity.test(entity.index);
    }

    core::uuid selection_set::primary() const noexcept {
        return mPrimary;
    }

    void selection_set::refresh_primary() noexcept {
        if (contains(mPrimary)) {
            return;
        }
        mPrimary = mGuids.empty() ? core::uuid::null() : mGuids.front();
    }
}
