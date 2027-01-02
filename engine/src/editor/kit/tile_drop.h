#pragma once

#include "conjure/editor/kit/kit_context.h"

#include <string_view>

namespace conjure::editor::kit {

    // An enclosing drop target can own the tile without ending the drag or hiding the widgets inside it.
    class tile_drop_scope final {
        private:
            kit_context *mKit = nullptr;
            bool mPrevious = false;

        public:
            explicit tile_drop_scope(bool take) noexcept : mKit(take ? current() : nullptr) {
                if (mKit) {
                    mPrevious = mKit->mTileTaken;
                    mKit->mTileTaken = true;
                }
            }

            ~tile_drop_scope() {
                if (mKit) {
                    mKit->mTileTaken = mPrevious;
                }
            }

            tile_drop_scope(const tile_drop_scope &) = delete;
            tile_drop_scope &operator=(const tile_drop_scope &) = delete;

            [[nodiscard]] static bool taken() noexcept {
                const auto *kit = current();
                return kit && kit->mTileTaken;
            }
    };

    // Scene submits its picture before the panel opens for drawing on this frame.
    [[nodiscard]] bool tile_over_window(std::string_view name) noexcept;
    void draw_drop_frame();

}
