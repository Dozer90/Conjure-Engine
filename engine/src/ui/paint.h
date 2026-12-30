#pragma once

#include "conjure/ui/context.h"
#include "conjure/ui/draw_data.h"
#include "conjure/ui/handles.h"
#include "ui/affine_2d.h"
#include "ui/elements/elements.h"

#include "conjure/core/math.h"
#include "conjure/core/types.h"
#include "conjure/text/glyph_pool.h"

#include <array>
#include <span>
#include <vector>

// Step 4.8 (docs/design/19_ui_system.md 13.1, 12.1.7, 12.1.8, 14.2): paints a context's presented instances, in
// presentation order and tree order within each, into its draw_data, and rebuilds the hit list the next frame's step
// 1 tests. A frame of text is complete: every label's glyphs are looked up first, the pool rasterises the requests
// once, and only then is anything drawn, so a glyph asked for this frame is drawn this frame and a glyph the full pool
// turns away draws the tofu box this frame.
//
// A node's render transform (11.1) moves its subtree here and in the hit list, never in layout. Everything is made in
// laid-out pixels and the draw_writer puts the corners on the surface, so quads under different transforms still share
// a command, and a glyph is the one its layout size asks for whatever the transform (D53). Where the composed transform
// is a translation with whole scales the result stands on whole pixels, as it does without one; any other is drawn as
// it falls, and a label's text then keeps its own pixels and moves in one piece.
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
    /// no area are dropped. A quad is given in laid-out pixels and drawn where the transform puts its corners.
    /// </summary>
    class draw_writer {
        private:
            draw_data *mOut = nullptr;
            math::rect mClip = {};
            affine_2d mTransform = {};

        public:
            draw_writer(draw_data &out, const math::rect &clip) noexcept;

        public:
            /// <summary>
            /// The clip of the quads that follow, on the surface (11.4).
            /// </summary>
            void set_clip(const math::rect &clip) noexcept {
                mClip = clip;
            }

            /// <summary>
            /// From laid-out pixels to the surface, for the quads that follow (11.1).
            /// </summary>
            void set_transform(const affine_2d &transform) noexcept {
                mTransform = transform;
            }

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
    /// The shared layout cache, dynamic glyphs, rasterisation jobs (null for this thread) and font provider.
    /// Late layouts read the resident pages instead of requesting glyphs. With neither pool, only baked text draws.
    /// </summary>
    struct paint_services {
        text::layout_cache *layouts = nullptr;
        text::glyph_pool *pool = nullptr;
        core::jobs::job_system *jobs = nullptr;
        const font_provider *fonts = nullptr;
        const text::glyph_pool *resident = nullptr;     // after rasterisation, in place of the writable pool
    };

    /// <summary>
    /// Shared by drawing and dragging. The thumb centre travels between the two inset endpoints.
    /// </summary>
    struct slider_track {
        f32 start = 0.0f;
        f32 travel = 0.0f;
        f32 radius = 0.0f;
        f32 knobHalfHeight = 0.0f;
        f32 trackHalfHeight = 0.0f;
        f32 left = 0.0f;
        f32 right = 0.0f;

        slider_track(const math::rect &rect, const slider_spec &spec, f32 scale) noexcept;
        [[nodiscard]] f32 centre(const slider_spec &spec, f32 value) const noexcept;
    };

    /// <summary>
    /// Active input stops of one context. Selection lives on the element across focus moves.
    /// </summary>
    struct control_targets {
        element_handle hovered = {};
        element_handle pressed = {};
        std::array<element_handle, MAX_PLAYERS> focused = {};
        std::array<element_handle, MAX_PLAYERS> held = {};

        [[nodiscard]] bool operator==(const control_targets &) const = default;
    };

    /// <summary>
    /// The context paint draws for: its surface (pixels of its target, also the clip) and its target. 'scale' is for
    /// look_up_label; painter::paint draws every tree at the scale it was laid out at.
    /// </summary>
    struct paint_frame {
        math::rect surface = {};
        f32 scale = 0.0f;
        renderer_target_ref target = {};
        control_targets controls = {};
    };

    /// <summary>
    /// A pixel-snapped rectangle (11.3): rectangles snap to whole pixels at paint.
    /// </summary>
    [[nodiscard]] math::rect snap_rect(const math::rect &rect) noexcept;

    /// <summary>
    /// A packed display colour with its alpha times an opacity from 0 to 1 (13.1: opacity multiplies down the tree).
    /// </summary>
    [[nodiscard]] u32 fade_colour(u32 colour, f32 opacity) noexcept;

    /// <summary>
    /// A box-drawing element's fill (panel and button, 13.1): one SOLID quad, none when fully transparent. 'opacity' is
    /// the element's and its ancestors'.
    /// </summary>
    void paint_box(const math::vec4 &colour, const math::rect &rect, f32 opacity, draw_writer &out);

    /// <summary>
    /// An image (13.1): one IMAGE quad of its texture in its tint, or a SOLID quad of the tint for no image. With
    /// "slice" insets it is nine: the corners keep their size (the image's pixels times 'scale'), the edges stretch
    /// along themselves and the middle both ways. Corners that do not fit shrink together; until the image's size is
    /// known it is one quad.
    /// </summary>
    void paint_image(
      const element &image,
      const program_node &node,
      const math::rect &rect,
      f32 scale,
      f32 opacity,
      draw_writer &out
    );

    /// <summary>
    /// Lays out a label's text and looks up its glyphs, skipping those outside the clip (12.1.8); appends its slots to
    /// 'glyphs' and returns its run. 'rect' is the label's snapped rectangle, which places the text; 'width' is its
    /// width before snapping, which the text is laid out in. The frame's surface is the clip in the same laid-out
    /// pixels.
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
    /// Queues the glyphs of a tree's labels in the pool ahead of their first paint at 'scale' (12.1.8). 'lookedUp' says
    /// of each element of a painted tree whether paint looks its text up (painter::find_looked_up), which rasterises
    /// it, so only the other labels are queued; it is empty for a tree that is not painted. Adds every label's family
    /// that 'families' does not hold yet: their prewarm lists (glyph_pool::prewarm_closure) go after the labels of all
    /// trees, which text surely needs.
    /// </summary>
    void prewarm_labels(
      const element_tree &tree,
      std::span<const u8> lookedUp,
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
                f32 opacity = 1.0f;                     // its own times every ancestor's
                math::rect clip = {};                   // what every ancestor leaves of the surface (11.4)
                math::rect childClip = {};              // that, and what the node leaves its children and its text
                math::rect bleedClip = {};              // 'childClip' without the root's aspect frame (11.3)
                affine_2d composed = {};                // its own render transform, then every ancestor's (11.1)
                affine_2d toSurface = {};               // 'composed', its origin on a whole pixel where 'snaps'
                affine_2d fromSurface = {};             // the inverse of 'toSurface'
                bool snaps = true;                      // 'composed' keeps whole pixels whole
                bool shown = false;                     // visible and not flat, and every ancestor too
                bool enabled = false;
                bool lightBorder = false;
                math::vec4 fill = {};
                u32 ring = 0;

                void resolve(
                  const program_node &node, const element &box, element_handle handle, const control_targets &controls
                );

                // Whether the text of a label here can be seen. Paint looks no other up: its glyphs would take room in
                // the pool.
                [[nodiscard]] bool shows_text() const noexcept {
                    return shown && opacity > 0.0f && !childClip.is_empty();
                }

                // A laid-out rectangle as it is drawn: on whole pixels where the element snaps.
                [[nodiscard]] math::rect drawn(const math::rect &rect) const noexcept {
                    return snaps ? snap_rect(rect) : rect;
                }

                // Where a label's text starts from: its snapped rectangle moves by this to be where it was laid out.
                [[nodiscard]] math::vec2 text_shift(const math::rect &rect) const noexcept {
                    return snaps ? math::vec2(0.0f) : rect.min - snap_rect(rect).min;
                }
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
              hit_list &hits,
              bool reuseHits = false
            );

            // Refresh focus from the new geometry before painting its highlights.
            void collect_hits(std::span<element_tree *const> trees, const paint_frame &frame, hit_list &hits);

            /// <summary>
            /// Sets 'out' to 1 for each element of a tree whose text paint looks up in 'frame', to 0 for the others.
            /// </summary>
            void find_looked_up(const element_tree &tree, const paint_frame &frame, std::vector<u8> &out);

        private:
            void inherit(const element_tree &tree, const paint_frame &frame);
    };
}
