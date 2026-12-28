#pragma once

#include "editor/ui/asset_pictures.h"

#include "conjure/core/types.h"

#include <string_view>

// The picture of the open project's icon: the asset project.json names, read as the Assets panel's tiles read theirs,
// or Conjure's own, the one compiled into the editor for its window. Private to conjure_editor_ui, as asset_pictures
// is. Without the renderer compiled in, and in a session without one, there is no picture. Main thread only.

namespace conjure::editor {
    class editor_context;
}

namespace conjure::editor::ui {

    /// <summary>
    /// What a project's icon shows: its ImGui texture, a square to be drawn whole (0 while there is none), and whether
    /// the project names a file that is no picture any more.
    /// </summary>
    struct project_icon_look {
        u64 texture = 0;
        bool missing = false;
    };

    class project_icon final {
        private:
            asset_pictures mPictures{picture_user::PROJECT_ICON};
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
            renderer::gpu_texture_id mOwn = {};         // Conjure's own, uploaded when it is first asked for
#endif
            [[maybe_unused]] const void *mBackend = nullptr;    // the ImGui renderer mOwn is registered with
            [[maybe_unused]] u64 mOwnTexture = 0;
            [[maybe_unused]] bool mOwnFailed = false;   // asked for once: it is compiled in, so it fails for good

        public:
            project_icon() = default;
            ~project_icon() = default;

            project_icon(const project_icon &) = delete;
            project_icon &operator=(const project_icon &) = delete;

        public:
            /// <summary>
            /// The icon for a project whose "icon" is 'path' (empty: Conjure's own), to be drawn 'side' pixels wide.
            /// Once per frame.
            /// </summary>
            [[nodiscard]] project_icon_look show(editor_context &context, std::string_view path, u32 side);

        private:
            [[nodiscard]] u64 show_own(editor_context &context);
    };
}
