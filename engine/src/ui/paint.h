#pragma once

#include "conjure/ui/draw_data.h"
#include "conjure/ui/handles.h"
#include "ui/elements/elements.h"

#include "conjure/core/math.h"
#include "conjure/core/types.h"
#include "conjure/text/glyph_pool.h"

#include <span>
#include <vector>

// Step 4.8 (docs/design/19_ui_system.md 13.1, 12.1.7, 12.1.8, 14.2): paints a context's presented instances, in
// presentation order and tree order within each, into its draw_data, and rebuilds the hit list the next frame's step
// 1 tests. A frame of text is complete: every label's glyphs are looked up first, the pool rasterises the requests
// once, and only then is anything drawn, so a glyph asked for this frame is drawn this frame and a glyph the full pool
// turns away draws the tofu box this frame.
//
//   pool.begin_frame();                                 // once per frame, before any context paints
//   painter.paint(trees, {.surface = surface, .scale = context.scale()}, services, drawData, router.hits());

namespace conjure::core::jobs {
    class job_system;
}

namespace conjure::ui::detail {

    class hit_list;

    /// <summary>
    /// The most effects a frame's paint holds: draw_vertex::params and draw_command::effect have 16 bits for the index.
    /// </summary>
    inline constexpr u32 MAX_TEXT_EFFECTS = 0xFFFF;

    /// <summary>
    /// Appends quads to a draw_data: four vertices and six indices each, a quad of the same material, texture, page
    /// and clip as the last command extending it (13.1's merge rule), and for SDF text of the same effect. Quads with
    /// no area are dropped.
    /// </summary>
    class draw_writer {
        private:
            draw_data *mOut = nullptr;
            math::rect mClip = {};

        public:
            draw_writer(draw_data &out, const math::rect &clip) noexcept;

        public:
            void quad(
              const math::rect &rect,
              const math::rect &uv,
              u32 colour,
              draw_material material,
              assets::asset_id texture = {},
              glyph_page_ref glyphs = {},
              const text_effect *effect = nullptr
            );

            void solid(const math::rect &rect, u32 colour) {
                quad(rect, {}, colour, draw_material::SOLID);
            }

        private:
            [[nodiscard]] u16 effect_index(const text_effect &effect);
    };

    /// <summary>
    /// One glyph of a label: where its pen sits (surface pixels; 'x' is snapped, except for a scaled baked image, and
    /// 'baseline' is its line's), what the pool or its family's baked pages answered, and how its image draws. Each
    /// glyph has its own pages and material, because a run may take its glyphs from several families of a fallback
    /// chain (12.1.16).
    /// </summary>
    struct glyph_slot {
        text::glyph_lookup lookup = {};
        f32 x = 0.0f;
        f32 baseline = 0.0f;
        f32 advance = 0.0f;
        glyph_page_ref pages = {.from = glyph_page_ref::source::DYNAMIC_POOL};      // the lookup sets the page
        u32 pageSize = text::GLYPH_POOL_PAGE_SIZE;
        text_effect effect = {};                // SDF_TEXT only
        draw_material material = draw_material::COVERAGE_TEXT;
        bool missing = false;                   // the missing-character glyph, which draws a box when it has no ink
    };

    /// <summary>
    /// One label's run of glyph slots, of all its lines, and what they share, measured before the pool rasterises and
    /// drawn after.
    /// </summary>
    struct text_run {
        u32 firstGlyph = 0;
        u32 glyphCount = 0;
        f32 ascender = 0.0f;
        f32 descender = 0.0f;
        f32 tofuStroke = 1.0f;                  // the tofu box's line width in pixels
        u32 colour = 0;
    };

    /// <summary>
    /// What paint reads: the layout cache measure shares, the DYNAMIC pool (null: only baked text is drawn), the
    /// jobs it rasterises on (null: this thread) and the font provider.
    /// </summary>
    struct paint_services {
        text::layout_cache *layouts = nullptr;
        text::glyph_pool *pool = nullptr;
        core::jobs::job_system *jobs = nullptr;
        const font_provider *fonts = nullptr;
    };

    /// <summary>
    /// The context paint draws for: its surface (pixels of its target, also the clip), its scale and its target.
    /// </summary>
    struct paint_frame {
        math::rect surface = {};
        f32 scale = 0.0f;
        renderer_target_ref target = {};
    };

    /// <summary>
    /// A pixel-snapped rectangle (11.3): rectangles snap to whole pixels at paint.
    /// </summary>
    [[nodiscard]] math::rect snap_rect(const math::rect &rect) noexcept;

    /// <summary>
    /// A box-drawing element's fill (panel and button, 13.1): one SOLID quad, none when fully transparent.
    /// </summary>
    void paint_box(const element &box, const math::rect &rect, draw_writer &out);

    /// <summary>
    /// An image (13.1): one IMAGE quad of its texture in its tint, or a SOLID quad of the tint for no image.
    /// </summary>
    void paint_image(const element &image, const math::rect &rect, draw_writer &out);

    /// <summary>
    /// Lays out a label's text and looks up its glyphs, skipping those outside the clip (12.1.8); appends its slots to
    /// 'glyphs' and returns its run. 'rect' is the label's snapped rectangle, which places the text; 'width' is its
    /// width before snapping, which the text is laid out in.
    /// </summary>
    [[nodiscard]] text_run look_up_label(
      const element &label,
      const program_node &node,
      const math::rect &rect,
      f32 width,
      const paint_frame &frame,
      const paint_services &services,
      std::vector<glyph_slot> &glyphs
    );

    /// <summary>
    /// Queues the glyphs of a tree's labels in the pool ahead of their first paint at 'scale' (12.1.8). 'shown' says
    /// the tree is painted this frame, which rasterises what shows, so only its hidden labels are queued. Adds every
    /// label's family that 'families' does not hold yet: their prewarm lists (glyph_pool::prewarm_closure) go after the
    /// labels of all trees, which text surely needs.
    /// </summary>
    void prewarm_labels(
      const element_tree &tree,
      bool shown,
      f32 scale,
      const paint_services &services,
      std::vector<text::font_family> &families
    );

    /// <summary>
    /// Draws a run whose lookups are final, in text order: COVERAGE_TEXT quads from the pool's pages or a RASTER
    /// family's own, SDF_TEXT quads from an SDF family's, the tofu box as SOLID quads.
    /// </summary>
    void draw_label(const text_run &run, std::span<const glyph_slot> glyphs, draw_writer &out);

    /// <summary>
    /// Paints contexts. Its scratch keeps its capacity, so a steady frame allocates nothing (22.2).
    /// </summary>
    class painter {
        private:
            struct node_state {
                element_handle target = {};             // the button at or above the node a press runs
                bool shown = false;                     // visible, and every ancestor too
                bool enabled = false;
            };

            std::vector<glyph_slot> mGlyphs = {};
            std::vector<text_run> mRuns = {};
            std::vector<node_state> mNodes = {};

        public:
            /// <summary>
            /// Paints 'trees' (presentation order; each laid out) into 'out' and 'hits', both cleared first, and clears
            /// each tree's paint mark. The pool's begin_frame() is the caller's, once per frame before any context
            /// paints; this calls its rasterise() once between the lookups and the drawing.
            /// </summary>
            void paint(
              std::span<element_tree *const> trees,
              const paint_frame &frame,
              const paint_services &services,
              draw_data &out,
              hit_list &hits
            );

        private:
            void inherit(const element_tree &tree);
    };
}
