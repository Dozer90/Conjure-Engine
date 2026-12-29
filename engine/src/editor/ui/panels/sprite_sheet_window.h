#pragma once

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER

#include "conjure/assets/asset_types.h"
#include "conjure/core/json/document.h"
#include "conjure/editor/editor_context.h"

#include <functional>
#include <memory>
#include <string>
#include <string_view>

namespace conjure::editor::ui {

    /// <summary>
    /// Cut Sprite Sheet, the window that cuts a picture into frames and clips. The Properties panel opens it, and it
    /// works on a copy of the picture's spriteSheet setting. Apply hands that copy back for one import. Any other way
    /// out drops it. Main thread only.
    /// </summary>
    class sprite_sheet_window final {
        public:
            static constexpr std::string_view KEY = "cut_sprite_sheet";
            static constexpr std::string_view APPLY = "Apply";

            /// <summary>
            /// Imports the picture with this value for its spriteSheet setting. Returns what went wrong, if anything.
            /// </summary>
            using import_cut = std::function<std::string(const assets::asset_id &, const core::json::document &)>;

        private:
            struct state;
            std::unique_ptr<state> mState{};

        public:
            sprite_sheet_window();
            ~sprite_sheet_window();

            sprite_sheet_window(const sprite_sheet_window &) = delete;
            sprite_sheet_window &operator=(const sprite_sheet_window &) = delete;

        public:
            /// <summary>
            /// Opens the window for a picture in the next draw. It starts from the settings in the sidecar with
            /// 'waiting', the edits that are not applied yet.
            /// </summary>
            void open(editor_context &context, const assets::asset_id &picture, const core::json::document &waiting);

            /// <summary>
            /// Draws the window while it is open. Call it every frame at the panel's own level, where nothing the
            /// panel does with its content can take the window away.
            /// </summary>
            void draw(editor_context &context);

            /// <summary>
            /// Runs the import of an Apply, one frame after the window has said so.
            /// </summary>
            void update(editor_context &context, const import_cut &import);

            /// <summary>
            /// Forgets the edits. The window closes in the next draw.
            /// </summary>
            void discard() noexcept;
    };
}

#endif
