#include "ui/runtime_parts.h"

#include "conjure/core/error.h"

#include <algorithm>

namespace conjure::ui::detail {

    core::result<void> screen_manager::queue_show_screen(instance_handle instance) {
        if (mQueue.size() >= MAX_MANAGER_OPERATIONS) {
            return core::make_error(
              ui_error::QUEUE_FULL,
              "a context queues at most {} manager operations in a frame",
              MAX_MANAGER_OPERATIONS
            );
        }
        mQueue.push_back(instance);
        return {};
    }

    u32 screen_manager::apply(const ui_context &context) {
        u32 applied = 0;
        for (const instance_handle instance : mQueue) {
            if (!context.is_alive(instance)) {
                continue;
            }
            mScreen = instance;
            ++applied;
        }
        mQueue.clear();
        return applied;
    }

    bool screen_manager::forget(instance_handle instance) noexcept {
        std::erase(mQueue, instance);
        if (mScreen != instance) {
            return false;
        }
        mScreen = {};
        return true;
    }

    void screen_manager::clear() noexcept {
        mQueue.clear();
        mScreen = {};
    }
}
