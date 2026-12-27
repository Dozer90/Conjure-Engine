#pragma once

#include "editor/ui/panels/session_actions.h"

#include "conjure/editor/kit/tokens.h"

#include "conjure/core/types.h"

#include <string_view>
#include <vector>

namespace conjure::editor::ui {

    struct session_span {
        std::string_view text = {};
        kit::colour_token colour = kit::colour_token::BODY_TEXT;
        f32 x = 0.0f;
        f32 y = 0.0f;
    };

    struct session_layout {
        session_action *row = nullptr;
        f32 top = 0.0f;
        f32 bottom = 0.0f;
        bool nested = false;
        std::vector<session_span> sent = {};
        std::vector<session_span> received = {};
    };

    class session_view {
        private:
            // Pointers and spans into actions are only used on a matching revision. The anchor outlives eviction.
            std::vector<session_layout> mLayout = {};
            u64 mRevision = 0;
            u64 mAnchor = 0;
            f32 mOffset = 0.0f;
            f32 mScroll = 0.0f;
            f32 mWidth = 0.0f;
            f32 mScale = 0.0f;
            f32 mAdvance = 0.0f;
            f32 mHeight = 0.0f;

        public:
            session_actions actions = {};

        public:
            void draw(f32 height);

        private:
            [[nodiscard]] f32 layout(f32 width, const kit::token_set &tokens, f32 advance);
            void add(session_action &row, const kit::token_set &tokens, bool nested);
    };
}
