#pragma once

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER

#include "editor/ui/panels/model_preview.h"
#include "editor/ui/scene_picture.h"

#include "conjure/editor/kit/layout.h"
#include "conjure/editor/theme.h"

#include "conjure/assets/asset_database.h"

#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace conjure::editor::ui {

    class model_tab {
        private:
            scene_picture mPicture{"Model"};
            model_camera mView = {};
            assets::asset_handle mSource = {};
            u64 mHash = 0;
            u64 mAttempt = 0;
            u64 mRevision = 0;
            u32 mVersion = 0;
            std::shared_ptr<model_preview> mStage = {};
            std::string mCollision = {};
            std::string mStats = {};
            std::string_view mReason = {};
            theme_fill mBackdrop = {};
            theme_colour mTheme = {};
            bool mWireComplete = true;
            bool mOutlineComplete = true;
            std::vector<model_line> mWire = {};
            std::vector<model_line> mOutline = {};
            math::mat4 mShownClip = math::mat4(1);
            bool mDrawn = false;
            bool mVisible = false;
            bool mDirty = false;
            bool mReady = false;
            bool mFit = true;
            bool mGrid = true;
            bool mShapes = false;
            bool mWireframe = false;
            bool mDragging = false;
            bool mMiddle = false;

        public:
            [[nodiscard]] bool dragging() const noexcept { return mVisible && mDragging; }
            void fit();
            void update(editor_context &context, assets::asset_id source);
            [[nodiscard]] bool submit(editor_context &context);
            [[nodiscard]] kit::rect draw(
              editor_context &context, kit::rect body, const assets::asset_record &file, u64 attempt,
              std::string_view collision
            );

        private:
            void clear();
            void refresh(editor_context &context, const assets::asset_record &file, u64 attempt,
              std::string_view collision);
            void toolbar(kit::rect area);
            void controls(kit::rect canvas);
    };
}

#endif
