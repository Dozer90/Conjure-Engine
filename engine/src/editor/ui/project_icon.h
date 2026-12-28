#pragma once

#include "editor/ui/asset_pictures.h"

#include "conjure/editor/kit/layout.h"
#include "conjure/editor/kit/paint.h"

#include "conjure/core/types.h"

#include <filesystem>
#include <string_view>

// A project's icon: as a picture (project_icon), and as the start screen draws it (draw_project_icon). Private to
// conjure_editor_ui, as asset_pictures is. Main thread only, draw_project_icon inside an ImGui frame.
//
// project_icon is the picture of the open project's icon: the asset project.json names, read as the Assets panel's
// tiles read theirs, or Conjure's own, the one compiled into the editor for its window. Without the renderer compiled
// in, and in a session without one, there is no picture.
//
// draw_project_icon draws a project's icon on the start screen (#469): beside a recent project and, small, beside each
// template of a new one. One function draws it everywhere. Every project has Conjure's icon until a project can choose
// its own (#492); that choice belongs in draw_project_icon, whose callers already say which project they mean.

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

    /// <summary>
    /// Conjure's own icon by its name in the kit's registry: the flame, its crescent and its sparkle in one colour.
    /// </summary>
    inline constexpr std::string_view CONJURE_ICON = "brand.mark";

    /// <summary>
    /// The share of a tile's side Conjure's icon fills.
    /// </summary>
    inline constexpr f32 PROJECT_ICON_SHARE = 0.8f;

    /// <summary>
    /// Draws the icon of the project whose .cnjr file is 'projectFile' (UTF-8 or native, as the recent list holds it)
    /// in the square 'area': today Conjure's icon in the accent on a tile with a faint edge, whatever the file. An
    /// empty path is a project that does not exist yet (a template's row). 'dimmed' draws it as a disabled widget is
    /// drawn (a project whose folder is gone).
    /// </summary>
    void draw_project_icon(
      const kit::painter &paint,
      const kit::rect &area,
      const editor_context &context,
      const std::filesystem::path &projectFile,
      bool dimmed = false
    );
}
