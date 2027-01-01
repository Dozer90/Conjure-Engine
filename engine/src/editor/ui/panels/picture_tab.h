#pragma once

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER

#include "editor/ui/panels/picture_view.h"

#include "conjure/assets/asset_database.h"
#include "conjure/renderer/renderer.h"
#include "conjure/renderer/texture_asset.h"

#include <memory>
#include <optional>
#include <string_view>
#include <vector>

namespace conjure::editor {
    class editor_context;
}

namespace conjure::editor::ui {

    /// At most 64 MiB of RGBA8 per visible canvas. Covered tabs retain only navigation state.
    struct picture_tiles {
        static constexpr u32 MAX_TILES = 256;
        u32 level = 0;
        math::uvec2 begin = {};
        math::uvec2 limit = {};
        math::uvec2 pixels = {};

        [[nodiscard]] static picture_tiles visible(const picture_view &view, bool sky);
        [[nodiscard]] bool contains(u32 mip, math::uvec2 index) const {
            return mip == level && index.x >= begin.x && index.x < limit.x && index.y >= begin.y && index.y < limit.y;
        }
    };

    /// One upload window across split views. At most one 256 KiB copy can be admitted per frame.
    struct picture_uploads {
        u64 frame = 0;
        f64 deadline = 0.0;
        bool submitted = false;

        void begin(u64 now, f64 seconds) {
            if (now != frame || deadline == 0.0) {
                frame = now;
                deadline = seconds + 0.001;
                submitted = false;
            }
        }

        [[nodiscard]] bool admit(f64 seconds) {
            if (submitted || seconds >= deadline) {
                return false;
            }
            submitted = true;
            return true;
        }
    };

    class picture_tab {
        private:
            struct block {
                u32 mip = 0;
                math::uvec2 index = {};

                [[nodiscard]] bool operator==(const block &) const = default;
            };

            struct page {
                block key = {};
                renderer::gpu_texture_id texture = {};
                u64 handle = 0;
                bool point = false;
            };

            struct answer;
            std::shared_ptr<answer> mRead = {};
            std::vector<page> mTiles = {};
            picture_tiles mShown = {};
            page mResident = {};
            renderer::imgui_renderer *mBackend = nullptr;
            std::optional<renderer::texture_asset::picture_info> mInfo = {};
            std::optional<renderer::sprite_grid> mGrid = {};
            picture_view mView = {};
            u64 mHash = 0;
            u64 mAttempt = 0;
            std::string_view mReason = {};
            bool mSky = false;
            bool mInitialised = false;
            bool mChecker = true;
            bool mFrames = true;
            bool mDragging = false;
            bool mMiddle = false;

        public:
            /// Returns the sidebar left for the shared Properties content.
            [[nodiscard]] kit::rect draw(
              editor_context &context, kit::rect body, const assets::asset_record &file,
              u64 attempt, picture_uploads &budget
            );
            void clear(editor_context &context);
            void fit() {
                mView.fit();
            }

        private:
            void request(editor_context &context, assets::asset_id id, std::optional<block> key);
            void receive(renderer::renderer *instance, picture_uploads &budget);
            void update_tiles(editor_context &context, assets::asset_id id);
            void draw_pixels(editor_context &context, assets::asset_id id);
            void toolbar(editor_context &context, kit::rect area);
            void controls(bool hovered);
            void overlay(bool hovered, u32 item) const;
    };
}

#endif
