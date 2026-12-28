#include "ui/runtime_parts.h"

#include "conjure/core/error.h"

#include <algorithm>

namespace conjure::ui::detail {

    bool screen_manager::stack::contains(instance_handle handle) const noexcept {
        for (usize at = 0; at < count; ++at) {
            if (entries[at] == handle) {
                return true;
            }
        }
        return false;
    }

    bool screen_manager::stack::hide(instance_handle handle) noexcept {
        if (entries[0] == handle) {
            entries[0] = {};
            return true;
        }
        for (usize at = 1; at < count; ++at) {
            if (entries[at] == handle) {
                count = at;
                return true;
            }
        }
        return false;
    }

    void screen_manager::execute(stack &result, request op) noexcept {
        switch (op.what) {
            case operation::SHOW:
                result.entries[0] = op.target;
                break;
            case operation::PUSH:
                if (result.count < result.entries.size() && !result.contains(op.target)) {
                    result.entries[result.count++] = op.target;
                }
                break;
            case operation::POP:
                if (result.count > 1 && result.top() == op.target) {
                    --result.count;
                }
                break;
            case operation::HIDE:
                result.hide(op.target);
                break;
        }
    }

    core::result<bool> screen_manager::queue(operation what, instance_handle target) {
        if (what == operation::POP) {
            if (mProjected.count == 1 || (target.is_valid() && target != mProjected.top())) {
                return false;
            }
            target = mProjected.top();
        }
        if (what == operation::PUSH) {
            if (mProjected.contains(target)) {
                return core::make_error(ui_error::ALREADY_PRESENTED, "this menu is already open");
            }
            if (mProjected.count == mProjected.entries.size()) {
                return core::make_error(ui_error::LIMIT_REACHED, "close a menu first. At most 16 can be open");
            }
        }
        if (mQueue.size() >= MAX_MANAGER_OPERATIONS) {
            return core::make_error(
              ui_error::QUEUE_FULL,
              "a context queues at most {} manager operations in a frame",
              MAX_MANAGER_OPERATIONS
            );
        }
        mQueue.push_back({what, target});
        execute(mProjected, mQueue.back());
        return true;
    }

    u32 screen_manager::apply() noexcept {
        const u32 applied = static_cast<u32>(mQueue.size());
        if (applied != 0) {
            mLive = mProjected;
            mQueue.clear();
        }
        return applied;
    }

    bool screen_manager::forget(instance_handle instance) noexcept {
        const bool changed = mLive.hide(instance);
        std::erase_if(mQueue, [instance](const request &op) { return op.target == instance; });
        mProjected = mLive;
        for (const request op : mQueue) {
            execute(mProjected, op);
        }
        return changed;
    }

    void screen_manager::clear() noexcept {
        mQueue.clear();
        mLive = {};
        mProjected = {};
    }
}
