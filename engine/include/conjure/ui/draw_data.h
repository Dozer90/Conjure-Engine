#pragma once

#include "conjure/ui/handles.h"

#include "conjure/assets/asset_types.h"
#include "conjure/core/api.h"
#include "conjure/core/math.h"
#include "conjure/core/types.h"

#include <cstddef>
#include <type_traits>
#include <vector>

// What one context paints in a frame (docs/design/19_ui_system.md 13.1): vertices in pixels of the context's target,
// indices and commands, shaped like an ImGui draw list. Extraction (13.2) copies vertices and indices flat into the
// renderer's ui_draw_list, whose ui_vertex has this layout, and converts each command's texture or glyph page to a
// GPU texture once. The material order matches renderer::ui_material; later waves append materials and records.
//
//   ui::draw_data &out = ...;
//   out.vertices.push_back({.position = {0.0f, 0.0f}, .uv = {0.0f, 0.0f}, .colour = WHITE});   // ... four corners
//   out.indices.insert(out.indices.end(), {0, 1, 2, 0, 2, 3});
//   out.commands.push_back({.clip = surface, .indexCount = 6, .material = ui::draw_material::SOLID});

namespace conjure::ui {

    /// <summary>
    /// How a command colours what it covers (19 13.1, 13.3), in renderer::ui_material's order.
    /// </summary>
    enum class draw_material : u8 {
        SOLID = 0,      // the vertex colour
        IMAGE,          // the vertex colour times the command's image
        SDF_TEXT,       // the vertex colour, its alpha times a signed distance field page's coverage
        COVERAGE_TEXT   // the vertex colour, its alpha times a one-channel coverage page (DYNAMIC text)
    };

    /// <summary>
    /// One vertex, 24 bytes, laid out as renderer::ui_vertex so extraction copies whole arrays.
    /// </summary>
    struct draw_vertex {
        math::vec2 position = math::vec2(0.0f);     // pixels of the context's target
        math::vec2 uv = math::vec2(0.0f);           // a fraction of the command's texture or page
        u32 colour = 0;                             // straight-alpha RGBA8, display-referred, red in the low byte
        u32 params = 0;                             // see draw_vertex_params
    };

    /// <summary>
    /// The bits of draw_vertex::params (19 13.1, 13.6.9): the low 16, for SDF_TEXT, hold the index into
    /// draw_data::effects that the command's effect also holds; the high 16 hold an occlusion slot + 1 (0: none),
    /// which this build always writes 0 (occlusion is a later wave).
    /// </summary>
    [[nodiscard]] constexpr u32 draw_vertex_params(u16 effect, u16 occlusionSlotPlusOne = 0) noexcept {
        return static_cast<u32>(effect) | (static_cast<u32>(occlusionSlotPlusOne) << 16);
    }

    static_assert(sizeof(draw_vertex) == 24, "draw_vertex is copied flat into renderer::ui_vertex");
    static_assert(offsetof(draw_vertex, uv) == 8, "draw_vertex::uv offset matches renderer::ui_vertex");
    static_assert(offsetof(draw_vertex, colour) == 16, "draw_vertex::colour offset matches renderer::ui_vertex");
    static_assert(offsetof(draw_vertex, params) == 20, "draw_vertex::params offset matches renderer::ui_vertex");
    static_assert(std::is_trivially_copyable_v<draw_vertex>, "draw_vertex is copied flat");

    /// <summary>
    /// The glyph page a text command samples (19 13.1): a page of a font document's cooked payload, or a page of the
    /// DYNAMIC pool; and how it samples it.
    /// </summary>
    struct glyph_page_ref {
        /// <summary>
        /// Where the page lives.
        /// </summary>
        enum class source : u8 {
            FONT_PAGE,      // a page of the font document 'font'
            DYNAMIC_POOL    // a page of the DYNAMIC pool
        };

        assets::asset_id font = {};                 // FONT_PAGE: the font document whose payload holds the page
        // FONT_PAGE: that payload's font_family::identity(). A reloaded font's pages hold other places, so a command
        // painted before the reload must not sample them.
        u64 family = 0;
        u16 page = 0;                               // the page in that payload, or in the pool
        source from = source::FONT_PAGE;
        bool nearest = false;                       // COVERAGE_TEXT: sampled nearest, not bilinearly (a pixel font)

        [[nodiscard]] bool operator==(const glyph_page_ref &) const noexcept = default;
    };

    /// <summary>
    /// One draw: a range of indices under one clip, texture or page, and material. Adjacent commands merge only
    /// when all of these match (13.1).
    /// </summary>
    struct draw_command {
        math::rect clip = {};                       // pixels; the intersection of every clip above the element
        assets::asset_id texture = {};              // IMAGE: the image's texture asset
        glyph_page_ref glyphs = {};                 // SDF_TEXT and COVERAGE_TEXT: the page
        u32 firstIndex = 0;
        u32 indexCount = 0;                         // triangles three by three
        draw_material material = draw_material::SOLID;
        u16 effect = 0;                             // SDF_TEXT: index into draw_data::effects
    };

    /// <summary>
    /// How an SDF_TEXT command turns distance into coverage (19 13.1, 13.3). Outlines and shadows are appended by
    /// later waves.
    /// </summary>
    struct text_effect {
        f32 softness = 1.0f;                        // the coverage ramp in target pixels, at least 1
        f32 edgeGain = 0.0f;                        // 13.3's coverage gain, computed once at paint

        [[nodiscard]] bool operator==(const text_effect &) const noexcept = default;
    };

    /// <summary>
    /// A context's paint for one frame. clear() keeps capacity, so a context repainting each frame allocates
    /// nothing in a steady frame (22.2).
    /// </summary>
    struct CONJURE_API draw_data {
        std::vector<draw_vertex> vertices = {};
        std::vector<u32> indices = {};
        std::vector<draw_command> commands = {};
        std::vector<text_effect> effects = {};
        math::urect viewport = {};                  // the context's surface in its target
        renderer_target_ref target = {};            // the null reference is the game view

        /// <summary>
        /// Empties the arrays, keeping their capacity, and resets the viewport and target.
        /// </summary>
        void clear() noexcept;

        /// <summary>
        /// True when nothing is drawn.
        /// </summary>
        [[nodiscard]] bool empty() const noexcept {
            return commands.empty();
        }
    };

    /// <summary>
    /// Packs a linear COLOUR value, clamped to [0, 1], into a draw_vertex colour: each channel encoded once to
    /// display-referred sRGB (alpha stays linear), rounded to 8 bits, red in the low byte (13.1, 13.3).
    /// </summary>
    [[nodiscard]] CONJURE_API u32 pack_display_colour(math::vec4 linearColour) noexcept;
}
