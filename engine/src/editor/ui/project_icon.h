#pragma once

#include "editor/ui/asset_pictures.h"

#include "conjure/editor/kit/layout.h"
#include "conjure/editor/kit/paint.h"

#include "conjure/core/types.h"

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

// A project's icon (#469, #492): the picture project.json names, or Conjure's own. Private to conjure_editor_ui, as
// asset_pictures is. Without the renderer compiled in, and in a session without one, there are no pictures. Main thread
// only, draw_project_icon inside an ImGui frame.
//
// - project_icon is the open project's, for Project Settings: the asset is read as the Assets panel's tiles read
//   theirs.
// - recent_icons are those of the projects on the start screen. None of them is open, so there is no asset database to
//   ask: a job reads the project file and the picture beside it.
// - draw_project_icon draws one on the start screen: beside a recent project and, small, beside each template of a new
//   one. Where there is no picture it draws Conjure's icon in the accent, and Project Settings then does the same.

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

        public:
            project_icon() = default;
            ~project_icon() = default;

            project_icon(const project_icon &) = delete;
            project_icon &operator=(const project_icon &) = delete;

        public:
            /// <summary>
            /// The icon for a project whose "icon" is 'path', to be drawn 'side' pixels wide. An empty path has no
            /// picture: draw_project_icon draws Conjure's icon. Once per frame.
            /// </summary>
            [[nodiscard]] project_icon_look show(editor_context &context, std::string_view path, u32 side);
    };

    /// <summary>
    /// The pictures the recent projects name as their icons, read small. A job reads one project after the other: a
    /// project may lie on a drive that takes long to answer, and the engine waits for every job when it stops.
    /// </summary>
    class recent_icons final {
        private:
            struct reads;

            struct shown_picture {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
                renderer::gpu_texture_id texture = {};
#endif
                u64 imguiTexture = 0;                           // 0: Conjure's icon is drawn
                u64 number = 0;                                 // its own among the pictures: their ids are made of it
                bool wanted = true;                             // to be read
            };

            std::shared_ptr<reads> mReads;                      // what the job and the pictures share
            std::map<std::string, shown_picture, std::less<>> mPictures = {};   // by project file, UTF-8
            [[maybe_unused]] const void *mBackend = nullptr;    // the ImGui renderer the textures are registered with
            [[maybe_unused]] u32 mSide = 0;                     // the side the pictures are read for
            [[maybe_unused]] bool mReading = false;             // a read runs, or its result is not taken yet

        public:
            recent_icons();
            ~recent_icons();

            recent_icons(const recent_icons &) = delete;
            recent_icons &operator=(const recent_icons &) = delete;

        public:
            /// <summary>
            /// Begins a frame of icons, before the first is shown: takes what a job has read since the last one. Only
            /// here does a picture go, so one that a row shows stays the frame's.
            /// </summary>
            void begin(editor_context &context);

            /// <summary>
            /// The ImGui texture of the icon of the project whose file is 'projectFile' (UTF-8), a square to be drawn
            /// whole, 'side' pixels wide. After the frame's begin(). 0 while a job has not read it yet, for an empty
            /// path, for a project without a picture of its own, and for one whose picture is missing, broken, or
            /// outside the project's folder: Conjure's icon stands in for all of them.
            /// </summary>
            [[nodiscard]] u64 show(editor_context &context, std::string_view projectFile, u32 side);

            /// <summary>
            /// An Example Projects cover from its bundled picture instead of a recent project file. Keeps
            /// the whole rectangular image for cropping at the size of the card.
            /// </summary>
            [[nodiscard]] u64 cover(editor_context &context, std::string_view picture) {
                return request(context, picture, 0, true);
            }

            /// <summary>
            /// Has every icon read again when it is next shown. What is there stays until then.
            /// </summary>
            void ask_again() noexcept;

        private:
            [[nodiscard]] u64 request(editor_context &context, std::string_view path, u32 side, bool cover);
            void take_finished(editor_context &context);
            void let_go(editor_context &context, shown_picture &entry);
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
    /// Draws a project's icon in the square 'area', on a tile with a faint edge: 'picture' (recent_icons::show) over
    /// the whole tile, or Conjure's icon in the accent for 0, as a project that does not exist yet has it (a template's
    /// row). 'dimmed' draws it as a disabled widget is drawn (a project whose folder is gone). The tile's corners are a
    /// field's without a 'cornerRadius', in pixels.
    /// </summary>
    void draw_project_icon(
      const kit::painter &paint,
      const kit::rect &area,
      u64 picture = 0,
      bool dimmed = false,
      std::optional<f32> cornerRadius = std::nullopt
    );
}
