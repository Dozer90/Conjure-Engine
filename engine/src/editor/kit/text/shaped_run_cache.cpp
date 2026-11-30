#include "editor/kit/text/shaped_run_cache.h"

#include "conjure/core/hash.h"

#include <algorithm>

namespace conjure::editor::kit::text {

    /*===========================================================================*/
    /*===========================================================================*/
    // Constructors and destructors

    shaped_run_cache::shaped_run_cache(u32 capacity) :
        mCapacity(std::max(capacity, 1u)) {
        mEntries.reserve(mCapacity);
        mIndex.reserve(mCapacity);
    }

    shaped_run_cache::~shaped_run_cache() = default;

    /*===========================================================================*/
    /*===========================================================================*/
    // Public methods

    u64 shaped_run_cache::key_of(u32 role, std::string_view text) noexcept {
        // The role seeds the hash, so one text in two roles is two keys.
        u64 seed = core::hash::FNV1A64_OFFSET_BASIS;
        for (u32 shift = 0; shift < 32; shift += 8) {
            seed = core::hash::fnv1a64_step(seed, static_cast<u8>(role >> shift));
        }
        return core::hash::fnv1a64(text, seed);
    }

    const shaped_run *shaped_run_cache::find(u64 key, std::string_view text) noexcept {
        const auto [first, last] = mIndex.equal_range(key);
        for (auto found = first; found != last; ++found) {
            const u32 index = found->second;
            if (mEntries[index].run.source != text) {
                continue;
            }
            unlink(index);
            link_newest(index);
            ++mHits;
            return &mEntries[index].run;
        }
        ++mMisses;
        return nullptr;
    }

    shaped_run &shaped_run_cache::insert(u64 key, std::string_view text) {
        u32 index = NO_ENTRY;
        if (mEntries.size() < mCapacity) {
            index = static_cast<u32>(mEntries.size());
            mEntries.emplace_back();
        } else {
            // The least recently used entry makes room; its buffers keep their capacity for the new run.
            index = mOldest;
            const auto [first, last] = mIndex.equal_range(mEntries[index].key);
            for (auto found = first; found != last; ++found) {
                if (found->second == index) {
                    mIndex.erase(found);
                    break;
                }
            }
            unlink(index);
            ++mEvictions;
        }
        entry &slot = mEntries[index];
        slot.key = key;
        slot.run.source.assign(text);
        slot.run.cells.clear();
        slot.run.changed = false;
        mIndex.emplace(key, index);
        link_newest(index);
        return slot.run;
    }

    void shaped_run_cache::clear() noexcept {
        mEntries.clear();
        mIndex.clear();
        mNewest = NO_ENTRY;
        mOldest = NO_ENTRY;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Private methods

    void shaped_run_cache::unlink(u32 index) noexcept {
        entry &slot = mEntries[index];
        if (slot.newer != NO_ENTRY) {
            mEntries[slot.newer].older = slot.older;
        } else {
            mNewest = slot.older;
        }
        if (slot.older != NO_ENTRY) {
            mEntries[slot.older].newer = slot.newer;
        } else {
            mOldest = slot.newer;
        }
        slot.newer = NO_ENTRY;
        slot.older = NO_ENTRY;
    }

    void shaped_run_cache::link_newest(u32 index) noexcept {
        entry &slot = mEntries[index];
        slot.newer = NO_ENTRY;
        slot.older = mNewest;
        if (mNewest != NO_ENTRY) {
            mEntries[mNewest].newer = index;
        }
        mNewest = index;
        if (mOldest == NO_ENTRY) {
            mOldest = index;
        }
    }
}
