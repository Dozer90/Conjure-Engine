#include "conjure/testing/fake_ui_router.h"

#include "conjure/engine/application.h"

namespace conjure::testing {

    fake_ui_router::fake_ui_router() {}

    fake_ui_router::~fake_ui_router() {}

    bool fake_ui_router::route_event(const platform::event &event) {
        ++mRouteCount;
        if (mRecord) {
            mRouted.emplace_back(platform::to_string(event));
        }
        if (mRemoveFrom != nullptr) {
            engine::application *owner = mRemoveFrom;
            mRemoveFrom = nullptr;
            owner->set_ui_event_router(nullptr);
        }
        return mConsumeAll;
    }

    engine::ui_capture_flags fake_ui_router::settle_capture_flags() {
        ++mSettleCount;
        if (mRecord) {
            mRoutedAtSettle.push_back(mRouteCount);
        }
        if (mRemoveOnSettle != nullptr) {
            engine::application *owner = mRemoveOnSettle;
            mRemoveOnSettle = nullptr;
            owner->set_ui_event_router(nullptr);
        }
        return mFlags;
    }

    bool fake_ui_router::saw(std::string_view text) const {
        for (const std::string &entry : mRouted) {
            if (entry.find(text) != std::string::npos) {
                return true;
            }
        }
        return false;
    }

    void fake_ui_router::clear() noexcept {
        mRouted.clear();
        mRoutedAtSettle.clear();
        mRouteCount = 0;
        mSettleCount = 0;
    }
}
