#pragma once

#include "conjure/assets/asset_types.h"
#include "conjure/core/types.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/renderer/gpu_ids.h"
#endif

#include <map>
#include <memory>
#include <vector>

// The pictures the Assets panel's tiles show (#183): a texture's own, read small from its cooked file.
//
// - Only what is on screen is read: a tile asks for its picture as it is drawn (show()), and what no tile asked for in
//   a frame is not started. A job reads one small level of the cooked file (renderer::texture_asset::read_preview), at
//   most MAX_READS at a time, so scrolling fast through a folder stays cheap; the asset itself is never loaded.
// - The picture goes to the renderer under an id of its own, so the game's copy of the texture is never touched. Until
//   it is there, and for a file that cannot be read this way, show() gives 0 and the tile keeps its icon.
// - A reimport changes the asset's payload hash, by which a tile asks: the picture is read again.
// - Memory has a hard limit, MAX_BYTES and MAX_PICTURES: the pictures shown longest ago go first, one on screen never
//   does, and past the limit the tiles left over keep their icons. Each picture takes one of the 2048 samplers D3D12
//   lets shaders see at a time, which the scene's materials need too: hence the limit on their number.
//
// Private to conjure_editor_ui, as scene_picture is: the renderer is a private dependency of the editor libraries.
// Without the renderer compiled in, and in a session without one, there are no pictures. Main thread only; the job
// holds what it needs, so the pictures may go while a read runs.

namespace conjure::editor {
    class editor_context;
}

namespace conjure::renderer {
    class texture_asset;
}

namespace conjure::editor::ui {

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    /// <summary>
    /// Whether a picture has nothing to see in it: no texel of its first level has any alpha. Any thread.
    /// </summary>
    [[nodiscard]] bool is_transparent(const renderer::texture_asset &picture) noexcept;
#endif

    /// <summary>
    /// Who shows the pictures. Each has its own copies on the graphics card, so none lets another's go.
    /// </summary>
    enum class picture_user : u8 {
        TILE,                                                   // the Assets panel's tiles
        PROPERTIES,                                             // the Properties panel
        PICKER,                                                 // the workspace's shared field previews
        PROJECT_ICON                                            // Project Settings
    };

    class asset_pictures final {
        public:
            /// <summary>
            /// The most memory the pictures take on the graphics card together, and their most.
            /// </summary>
            static constexpr u64 MAX_BYTES = 64 * MIB;
            static constexpr usize MAX_PICTURES = 512;

            /// <summary>
            /// The most reads that run at a time.
            /// </summary>
            static constexpr u32 MAX_READS = 2;

            /// <summary>
            /// The largest side asked of a picture, in pixels: past it a tile enlarges its picture a little.
            /// </summary>
            static constexpr u32 MAX_SIDE = 256;

        private:
            struct reads;

            struct picture {
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
                renderer::gpu_texture_id texture = {};
#endif
                u64 imguiTexture = 0;
                u64 payloadHash = 0;                            // of the read asked for last
                u64 bytes = 0;
                u64 lastShown = 0;                              // the frame a tile last asked for it
                f64 retryAt = 0.0;                              // on the default clock; 0: not to be read again
                bool pending = false;                           // a read runs
                bool wanted = true;                             // to be read
            };

            std::shared_ptr<reads> mReads;                      // what the jobs and the pictures share
            std::map<assets::asset_id, picture> mPictures = {};     // by the texture's id
            std::vector<assets::asset_id> mWanted = {};         // asked for this frame and not read yet, in tile order
            [[maybe_unused]] const void *mBackend = nullptr;    // the ImGui renderer the textures are registered with
            u64 mBytes = 0;                                     // of the pictures uploaded
            [[maybe_unused]] u64 mFrame = 0;
            [[maybe_unused]] u32 mSide = 0;                     // the side the pictures were read for
            u32 mReading = 0;                                   // reads started whose results are not taken yet
            [[maybe_unused]] picture_user mUser = picture_user::TILE;

        public:
            explicit asset_pictures(picture_user user = picture_user::TILE);
            ~asset_pictures();

            asset_pictures(const asset_pictures &) = delete;
            asset_pictures &operator=(const asset_pictures &) = delete;

        public:
            /// <summary>
            /// Begins a frame of tiles whose pictures are 'side' pixels wide on screen (at most MAX_SIDE is read; other
            /// pixels than the last frame's read every picture again) and hands finished reads to the renderer.
            /// </summary>
            void begin(editor_context &context, u32 side);

            /// <summary>
            /// The ImGui texture of a texture asset's picture, a square to be drawn whole; 0 while there is none.
            /// 'payloadHash' is its record's (0, never imported: no picture). Between begin() and end().
            /// </summary>
            [[nodiscard]] u64 show(editor_context &context, const assets::asset_id &id, u64 payloadHash);

            /// <summary>
            /// Ends the frame: lets pictures go that the limits have no room for and starts the next reads.
            /// </summary>
            void end(editor_context &context);

            /// <summary>
            /// Gives every picture back to the renderer (the tiles are not shown any more).
            /// </summary>
            void clear(editor_context &context);

            /// <summary>
            /// The id a texture's picture is uploaded under: never the texture's own, whose copy the game draws.
            /// </summary>
            [[nodiscard]] static assets::asset_id picture_id(
              const assets::asset_id &id,
              picture_user user = picture_user::TILE
            ) noexcept;

            /// <summary>
            /// The memory of the uploaded pictures, their number, and the reads whose results are not taken yet.
            /// </summary>
            [[nodiscard]] u64 bytes() const noexcept {
                return mBytes;
            }
            [[nodiscard]] usize uploaded() const noexcept;
            [[nodiscard]] u32 reading() const noexcept {
                return mReading;
            }

        private:
            void take_finished(editor_context &context);
            void let_go(editor_context &context, picture &entry);
            [[nodiscard]] bool make_room(editor_context &context, u64 bytes);
    };
}
