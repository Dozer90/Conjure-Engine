#pragma once

#include "conjure/editor/kit/layout.h"

#include "conjure/core/types.h"

#include <string_view>

namespace conjure::editor::kit::detail {

    struct view_frame;

    // A pixel-height list for expandable actions. Its caller submits the visible rows from its prefix heights and
    // may restore the reading position when an earlier action changes height or leaves the bounded list.
    class action_list final {
        private:
            view_frame *mFrame = nullptr;

        public:
            rect bounds = {};
            f32 scroll = 0.0f;
            bool follow = false;

        public:
            action_list(std::string_view key, const math::vec2 &size, f32 height, f32 restore);
            ~action_list();
            action_list(const action_list &) = delete;
            action_list &operator=(const action_list &) = delete;
            action_list(action_list &&) = delete;
            action_list &operator=(action_list &&) = delete;
    };
}
