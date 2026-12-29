#pragma once

#include "conjure/core/math.h"
#include "conjure/core/types.h"

#include <memory>
#include <string>
#include <string_view>

// A picture of the scene inside a panel (docs/design/04_editor.md 3.10, 3.14; code sweep F104): the render target
// a scene_view owns, the view drawn into it, and the target's colour texture registered with the ImGui renderer.
// The Scene panel shows the editor camera through kit::picture (04b 3.16.5), the Game panel the game camera.
// The target follows the picture rectangle in framebuffer pixels for Scene, Free Aspect, and ratios.
// A pixel or device preview supplies its own target size so the picture can scale without resizing the game.
//
// The three steps run at different points of a frame, so an owner can submit its view before any panel draws:
// set_rectangle() while the panel draws (screen rectangle and target pixels), render() to size the target and
// queue the view for this frame, shown_texture() for the texture to draw. The rules every owner gets from here:
// - render() uses the pixel size from the last set_rectangle() every frame, also while a splitter is
//   dragged (a resize waits for the GPU, in the frames whose size changed only). An owner that sets the rectangle
//   before render() never shows a stretched picture (the Game panel); one that renders before it draws (the Scene
//   panel, which must queue its view first, 04_editor.md 3.14) shows the last frame's size over the new rectangle
//   for one frame after each change;
// - no texture is handed out for a target that does not exist or a texture that was never registered, because the
//   ImGui renderer draws an unknown or stale texture with its font atlas;
// - the registration follows the colour texture: a target made again (destroyed behind the picture's back, or
//   after a failed resize) has a new colour texture, so the old handle is let go and the new one registered;
// - the destructor unregisters the texture only while the renderer that owns the target still has the ImGui
//   renderer it was registered with (an engine restart replaces both).
//
// The target's colour format is chosen at construction (picture_format): the Game panel's picture is RGBA8_UNORM,
// display-referred as the runtime's swapchain is, the Scene panel's keeps RGBA8_SRGB (docs/design/19_ui_system.md
// 13.3).
//
// Private to conjure_editor_ui: the renderer is a private dependency of the editor libraries. Without the renderer
// compiled in, render() queues nothing and shown_texture() is 0. Nothing here draws or includes ImGui: the pointer and
// the framebuffer scale come through the kit (kit/input.h).

namespace conjure::renderer {
    class renderer;
    struct render_view;
}

namespace conjure::editor {
    class scene_view;
}

namespace conjure::editor::ui {

    /// <summary>
    /// The colour format of a picture's render target, named after the rhi format it maps to (the rhi is not
    /// reachable here without the renderer). RGBA8_SRGB stores linear values the hardware encodes: a picture that
    /// only shows the scene. RGBA8_UNORM stores display-referred values, the runtime swapchain's format: a picture of
    /// what the game shows, game UI included.
    /// </summary>
    enum class picture_format : u8 {
        RGBA8_SRGB,
        RGBA8_UNORM,
    };

    class scene_picture {
        private:
            std::unique_ptr<scene_view> mView{};
            std::string mName = "";                         // in the warning when no target can be made
            picture_format mFormat = picture_format::RGBA8_SRGB;
            const void *mTextureOwner = nullptr;            // the ImGui renderer mTexture was registered with
            u64 mTexture = 0;                               // ImGui texture id of the picture; 0 = none
            u64 mRegisteredColour = 0;                      // the colour texture mTexture names (packed id)
            u64 mViewsSubmitted = 0;
            math::vec2 mOrigin = math::vec2(0.0f);
            math::vec2 mSize = math::vec2(0.0f);
            math::uvec2 mPixels = math::uvec2(0, 0);
            bool mHasRectangle = false;
            bool mPremultiplied = false;
            bool mFailureLogged = false;                    // one WARN per run of failures to make the target

        public:
            /// <summary>
            /// 'name' goes into the warning when no target can be made; 'format' is the target's colour format.
            /// </summary>
            explicit scene_picture(std::string_view name, picture_format format = picture_format::RGBA8_SRGB);
            ~scene_picture();

            scene_picture(const scene_picture &) = delete;
            scene_picture &operator=(const scene_picture &) = delete;
            scene_picture(scene_picture &&) = delete;
            scene_picture &operator=(scene_picture &&) = delete;

        public:
            /// <summary>
            /// Where the picture goes, in ImGui's logical units (screen position and size). The target follows the
            /// size times ImGui's framebuffer scale (kit::framebuffer_scale), at least one pixel a side, unless
            /// targetPixels gives the exact size for a scaled preview.
            /// </summary>
            void set_rectangle(
              const math::vec2 &origin,
              const math::vec2 &size,
              math::uvec2 targetPixels = math::uvec2(0)
            );

            /// <summary>
            /// The pixels a picture 'size' large in ImGui's logical units has: the size times ImGui's framebuffer
            /// scale, at least one pixel a side. The default when set_rectangle() has no explicit target size.
            /// </summary>
            [[nodiscard]] static math::uvec2 pixels_of(const math::vec2 &size);

            /// <summary>
            /// Sizes the target to the pixel size of the last set_rectangle() (pixel_size()), every frame and
            /// whatever the mouse buttons hold, waiting for the GPU only in a frame whose size changed; registers its
            /// colour texture with the renderer's ImGui renderer when there is one, and queues 'view' into it for this
            /// frame. False, with nothing queued, without a renderer, before the first set_rectangle() or when the
            /// target cannot be made (one WARN per run of failures).
            /// </summary>
            bool render(renderer::renderer *instance, const renderer::render_view &view);

            /// <summary>
            /// render() without a view: keeps the target and its registered texture so something else can draw into
            /// it (the game UI of a game with no camera, docs/design/19_ui_system.md 13.18). False when render()
            /// would be. Pass premultiplied for a view that keeps its coverage as alpha.
            /// </summary>
            bool prepare(renderer::renderer *instance, bool premultiplied = false);

            /// <summary>
            /// The ImGui texture id to draw the picture with in this frame (an ImTextureID): texture_id() while a
            /// rectangle is known, a target exists and its colour texture is the one registered with the ImGui
            /// renderer of the renderer that holds the target; 0 otherwise, when nothing may be drawn (an unknown
            /// texture would draw the font atlas). The target is opaque, unless the owner's view keeps the coverage as
            /// alpha (renderer::view_flags::KEEP_COVERAGE_ALPHA, as the Scene panel's does): then it is transparent
            /// where the scene drew nothing, over the backdrop the owner draws first.
            /// </summary>
            [[nodiscard]] u64 shown_texture() const noexcept;

            /// <summary>
            /// True while a render target exists.
            /// </summary>
            [[nodiscard]] bool has_target() const noexcept;

            /// <summary>
            /// The target's size in pixels; (0, 0) without a target.
            /// </summary>
            [[nodiscard]] math::uvec2 target_size() const noexcept;

            /// <summary>
            /// The target's id packed into an integer (renderer::render_target_id::to_u64); 0 without a target.
            /// </summary>
            [[nodiscard]] u64 target_id() const noexcept;

            /// <summary>
            /// The ImGui texture id the picture is drawn with; 0 while none is registered.
            /// </summary>
            [[nodiscard]] u64 texture_id() const noexcept {
                return mTexture;
            }

            /// <summary>
            /// Views render() queued since construction.
            /// </summary>
            [[nodiscard]] u64 views_submitted() const noexcept {
                return mViewsSubmitted;
            }

            /// <summary>
            /// The target's colour format, as constructed. Also the format's only reader in a build without the
            /// renderer, where render() creates no target.
            /// </summary>
            [[nodiscard]] picture_format format() const noexcept {
                return mFormat;
            }

            /// <summary>
            /// True once set_rectangle() was called.
            /// </summary>
            [[nodiscard]] bool has_rectangle() const noexcept {
                return mHasRectangle;
            }

            /// <summary>
            /// The rectangle of the last set_rectangle(), in ImGui's logical units (screen position and size, at
            /// least one unit a side).
            /// </summary>
            [[nodiscard]] const math::vec2 &origin() const noexcept {
                return mOrigin;
            }

            [[nodiscard]] const math::vec2 &size() const noexcept {
                return mSize;
            }

            /// <summary>
            /// The size render() keeps the target at: explicit targetPixels or the rectangle in framebuffer
            /// pixels, at least one a side; (0, 0) before the first set_rectangle(). Until the next render() or
            /// prepare() the target may still have its earlier size (target_size()).
            /// </summary>
            [[nodiscard]] const math::uvec2 &pixel_size() const noexcept {
                return mPixels;
            }

        private:
            void unregister_texture() noexcept;
    };
}
