#include "ui/input_router.h"
#include "ui/paint.h"

#include "conjure/text/glyph_pool.h"

#include <algorithm>
#include <cmath>

namespace conjure::ui::detail {

    namespace {

        u32 paint_pixels(f32 value) noexcept {
            return static_cast<u32>(std::max(std::round(value), 0.0f));
        }
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // draw_writer

    draw_writer::draw_writer(draw_data &out, const math::rect &clip) noexcept :
        mOut(&out),
        mClip(clip) {}

    void draw_writer::quad(
      const math::rect &rect,
      const math::rect &uv,
      u32 colour,
      draw_material material,
      assets::asset_id texture,
      glyph_page_ref glyphs
    ) {
        if (rect.is_empty()) {
            return;
        }
        draw_data &out = *mOut;
        const u32 base = static_cast<u32>(out.vertices.size());
        out.vertices.push_back({.position = rect.min, .uv = uv.min, .colour = colour});
        out.vertices.push_back({.position = {rect.max.x, rect.min.y}, .uv = {uv.max.x, uv.min.y}, .colour = colour});
        out.vertices.push_back({.position = rect.max, .uv = uv.max, .colour = colour});
        out.vertices.push_back({.position = {rect.min.x, rect.max.y}, .uv = {uv.min.x, uv.max.y}, .colour = colour});

        const u32 firstIndex = static_cast<u32>(out.indices.size());
        out.indices.insert(out.indices.end(), {base, base + 1, base + 2, base, base + 2, base + 3});

        if (!out.commands.empty()) {
            draw_command &last = out.commands.back();
            if (last.material == material && last.texture == texture && last.glyphs == glyphs && last.clip == mClip &&
                last.firstIndex + last.indexCount == firstIndex) {
                last.indexCount += 6;
                return;
            }
        }
        out.commands.push_back({
          .clip = mClip,
          .texture = texture,
          .glyphs = glyphs,
          .firstIndex = firstIndex,
          .indexCount = 6,
          .material = material,
        });
    }

    math::rect snap_rect(const math::rect &rect) noexcept {
        return {
          .min = {std::round(rect.min.x), std::round(rect.min.y)},
          .max = {std::round(rect.max.x), std::round(rect.max.y)},
        };
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // painter

    void painter::paint(
      std::span<element_tree *const> trees,
      const paint_frame &frame,
      const paint_services &services,
      draw_data &out,
      hit_list &hits
    ) {
        out.clear();
        hits.clear();
        mGlyphs.clear();
        mRuns.clear();
        out.viewport = {
          .x = paint_pixels(frame.surface.min.x),
          .y = paint_pixels(frame.surface.min.y),
          .width = paint_pixels(frame.surface.width()),
          .height = paint_pixels(frame.surface.height()),
        };
        out.target = frame.target;
        if (frame.surface.is_empty()) {
            for (element_tree *tree : trees) {
                tree->finish_paint();
            }
            return;
        }

        // Every label's glyphs are looked up before the pool rasterises, so the frame draws complete (12.1.8).
        for (const element_tree *tree : trees) {
            inherit(*tree);
            const std::span<const element> elements = tree->elements();
            for (usize index = 0; index < elements.size(); ++index) {
                if (mNodes[index].shown && elements[index].type == node_type::LABEL) {
                    const math::rect rect = snap_rect(elements[index].rect);
                    const program_node &node = tree->program()->nodes[index];
                    const f32 width = elements[index].rect.width();
                    mRuns.push_back(look_up_label(elements[index], node, rect, width, frame, services, mGlyphs));
                }
            }
        }
        if (services.pool != nullptr && !mGlyphs.empty()) {
            services.pool->rasterise(services.jobs);
            for (glyph_slot &slot : mGlyphs) {
                if (slot.lookup.status == text::glyph_lookup_status::REQUESTED) {
                    slot.lookup = services.pool->result(slot.lookup.request);
                }
            }
        }

        draw_writer writer(out, frame.surface);
        usize nextRun = 0;
        for (element_tree *tree : trees) {
            inherit(*tree);
            const std::span<const element> elements = tree->elements();
            for (usize index = 0; index < elements.size(); ++index) {
                const node_state &state = mNodes[index];
                if (!state.shown) {
                    continue;
                }
                const element &painted = elements[index];
                const math::rect rect = snap_rect(painted.rect);
                switch (painted.type) {
                    case node_type::PANEL:
                    case node_type::BUTTON:
                        paint_box(painted, rect, writer);
                        break;
                    case node_type::IMAGE:
                        paint_image(painted, rect, writer);
                        break;
                    case node_type::LABEL:
                        draw_label(mRuns[nextRun], mGlyphs, writer);
                        ++nextRun;
                        break;
                }
                // Only what the surface shows takes the pointer: the clip above, applied to the hit.
                const math::rect seen = rect.intersection(frame.surface);
                if (!seen.is_empty()) {
                    const element_handle handle = tree->handle_of(static_cast<u16>(index));
                    hits.add({.rect = seen, .element = handle, .target = state.target});
                }
            }
            tree->finish_paint();
        }
    }

    void painter::inherit(const element_tree &tree) {
        const std::span<const element> elements = tree.elements();
        mNodes.resize(elements.size());
        for (usize index = 0; index < elements.size(); ++index) {
            const u16 parent = tree.program()->nodes[index].parent;
            const node_state above =
              parent == PROGRAM_NONE ? node_state{.shown = true, .enabled = true} : mNodes[parent];
            node_state &state = mNodes[index];
            state.shown = above.shown && elements[index].visible;
            state.enabled = above.enabled && elements[index].enabled;
            state.target = button_takes_pointer(elements[index], state.shown, state.enabled)
              ? tree.handle_of(static_cast<u16>(index))
              : above.target;
        }
    }
}
