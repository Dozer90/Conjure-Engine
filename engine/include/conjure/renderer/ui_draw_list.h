#pragma once

#include "conjure/renderer/gpu_ids.h"

#include "conjure/core/api.h"
#include "conjure/core/math.h"
#include "conjure/core/types.h"
#include "conjure/rhi/texture_format.h"

#include <cstddef>
#include <type_traits>
#include <vector>

// The renderer's side of the game UI's draw data (docs/design/19_ui_system.md 13.1-13.4): one ui_draw_list per UI
// context and target, filled by extraction into render_scene::uiLists and drawn by ui_pass after the blit of the view
// that renders into the same target, so UI blends in display space above every 3D pass and every sprite. Vertices are
// in pixels of the target; colours are straight-alpha RGBA8, display-referred (sRGB-encoded) as authored.
//
//   ui_draw_list &list = scene.add_ui_list();
//   list.target = gamePanelTarget;                                   // an RGBA8_UNORM target (or the swapchain)
//   list.vertices = {{{0.0f, 0.0f}, {0.0f, 0.0f}, WHITE, 0}, ...};
//   list.indices = {0, 1, 2, 0, 2, 3};
//   list.commands.push_back({.clip = {{0.0f, 0.0f}, {64.0f, 32.0f}}, .indexCount = 6});
//
// A list is drawn only into a display-referred target (ui_target_is_display_referred); any other is refused with one
// WARN naming renderer_error::UI_TARGET_NOT_DISPLAY_REFERRED, so a divergent colour path cannot draw silently (13.8).

namespace conjure::renderer {

    /// <summary>
    /// How a UI command colours what it covers (docs/design/19_ui_system.md 13.1, 13.3). The values follow
    /// ui::draw_material's order, so extraction converts them as they are; later materials are appended when they
    /// are drawn.
    /// </summary>
    enum class ui_material : u8 {
        SOLID = 0,          // the vertex colour
        IMAGE,              // the vertex colour times the command's texture
        SDF_TEXT,           // the vertex colour, its alpha times the coverage of a signed distance field page
        COVERAGE_TEXT       // the vertex colour, its alpha times a one-channel coverage page (DYNAMIC text)
    };

    /// <summary>
    /// One UI vertex, laid out as ui::draw_vertex so extraction copies whole arrays (24 bytes).
    /// </summary>
    struct ui_vertex {
        math::vec2 position = math::vec2(0.0f);     // pixels of the list's target
        math::vec2 uv = math::vec2(0.0f);           // a fraction of the command's texture
        u32 colour = 0;                             // straight-alpha RGBA8, display-referred, red in the low byte
        u32 params = 0;                             // reserved for the text effects and occlusion of later stages
    };

    static_assert(sizeof(ui_vertex) == 24, "ui_vertex is copied flat from ui::draw_vertex");
    static_assert(offsetof(ui_vertex, uv) == 8, "ui_vertex::uv offset");
    static_assert(offsetof(ui_vertex, colour) == 16, "ui_vertex::colour offset");
    static_assert(std::is_trivially_copyable_v<ui_vertex>, "ui vertices are uploaded verbatim");

    /// <summary>
    /// One draw of a UI list: a range of its indices under one scissor, texture and material.
    /// </summary>
    struct ui_draw_command {
        // Pixels of the target: the intersection of every clip above the element. The scissor is ui_command_scissor
        // of it and the list's bounds; a command whose scissor is empty draws nothing.
        math::rect clip = {};
        // IMAGE: the image, by its own filter and with clamped edges whatever its wrap says, white while it is not
        // ready (or the id is invalid); SDF_TEXT and COVERAGE_TEXT: the one-channel page
        // (renderer::upload_glyph_page), sampled bilinearly unless 'nearest' is set, the command drawing nothing while
        // the page is not ready; SOLID reads none.
        gpu_texture_id texture = {};
        u32 firstIndex = 0;
        u32 indexCount = 0;                         // triangles three by three; a remainder of one or two is ignored
        // SDF_TEXT: the coverage slope per byte of distance, spreadPx * pxPerBakePx / (128 * softness), computed once
        // at paint (19_ui_system.md 13.3). A value that is negative, not finite or 2^20 or more refuses the command.
        f32 edgeGain = 0.0f;
        ui_material material = ui_material::SOLID;
        // COVERAGE_TEXT: the page is sampled nearest, for a pixel font at a whole-number ratio to its baked size.
        bool nearest = false;
    };

    /// <summary>
    /// The UI one context draws into one target in one frame. A list marked gamePicture is the game's own UI on the
    /// picture the player sees: when no camera view renders into its target that frame, the renderer gives the target
    /// a UI-only view (cleared to opaque black, the UI drawn on it), so screen UI needs no camera (19 13.4).
    /// </summary>
    struct CONJURE_API ui_draw_list {
        // invalid = the swapchain; a headless runtime has none, so its lists name its off-screen target
        render_target_id target = {};
        math::urect viewport = {};                  // pixels inside the target that bound every scissor; empty = all
        std::vector<ui_vertex> vertices = {};
        std::vector<u32> indices = {};
        std::vector<ui_draw_command> commands = {};
        bool gamePicture = false;                   // the game's UI on the game picture (set by the GAME extraction)

        /// <summary>
        /// Back to an empty list for the swapchain with no viewport, not the game picture's; the three arrays keep
        /// their capacity, so a list kept from frame to frame (render_scene::uiLists) does not allocate in a steady
        /// frame.
        /// </summary>
        void clear() noexcept;
    };

    /// <summary>
    /// The largest SDF_TEXT edge gain a command may carry (exclusive), the bound soft_raster's fixed-point coverage
    /// has: 2^20 per byte is a ramp far narrower than a pixel at any bake.
    /// </summary>
    inline constexpr f32 UI_MAX_EDGE_GAIN = 1048576.0f;

    /// <summary>
    /// True when a target of this format stores display-referred values the hardware does not encode: RGBA8_UNORM,
    /// or BGRA8_UNORM (a Vulkan swapchain's substitute for it). UI blends there in display space, as authoring tools
    /// and the CPU goldens do; a list naming any other target is refused (19_ui_system.md 13.3, 13.8).
    /// </summary>
    [[nodiscard]] constexpr bool ui_target_is_display_referred(rhi::texture_format format) noexcept {
        return format == rhi::texture_format::RGBA8_UNORM || format == rhi::texture_format::BGRA8_UNORM;
    }

    /// <summary>
    /// The scissor rectangle of a command: its clip clamped to 'bounds' (the list's viewport in target pixels) in
    /// floating point, then the minimum truncated and the maximum rounded up to whole pixels and clamped to 'bounds'
    /// again, so a fractional clip edge keeps the pixel it cuts through. This is the rule of the ImGui backend's
    /// scissor and of the CPU rasteriser the UI goldens use. A clip wholly outside 'bounds', with no area, inverted or
    /// with a NaN edge gives the empty rectangle {0, 0, 0, 0}, as does an empty 'bounds'.
    /// </summary>
    [[nodiscard]] CONJURE_API math::urect ui_command_scissor(
      const math::rect &clip,
      const math::urect &bounds
    ) noexcept;
}
