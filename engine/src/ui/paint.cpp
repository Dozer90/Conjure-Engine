#include "ui/input_router.h"
#include "ui/paint.h"

#include "conjure/text/glyph_pool.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <vector>

namespace conjure::ui::detail {

    namespace {

        u32 paint_pixels(f32 value) noexcept {
            return static_cast<u32>(std::max(std::round(value), 0.0f));
        }

        // The steepest edge SDF text is given: a steeper one looks the same, and ui_pass refuses 2^20 (13.3).
        constexpr f32 PAINT_MAX_EDGE_GAIN = 65536.0f;
        constexpr f32 LIGHT_BUTTON_LUMINANCE = 0.5f;

        f32 button_luminance(const math::vec4 &fill) noexcept {
            return fill.x * 0.213f + fill.y * 0.715f + fill.z * 0.072f;
        }

        // A light fill always has a positive channel. Bring that channel to one without changing the hue.
        math::vec4 bright_button_fill(const math::vec4 &fill) noexcept {
            const f32 peak = std::max({fill.x, fill.y, fill.z});
            return {fill.x / peak, fill.y / peak, fill.z / peak, fill.w};
        }

        // A clip is a scissor, which is whole pixels. Of an upright element it is those whose centres the element
        // covers, the ones its own fill draws; of a turned one every pixel the bounds touch. None for one without an
        // area.
        math::rect paint_clip(const math::rect &rect, bool upright) noexcept {
            if (rect.is_empty()) {
                return rect;
            }
            if (upright) {
                const auto first_centre = [](f32 edge) { return std::ceil(edge - 0.5f); };
                return {
                  .min = {first_centre(rect.min.x), first_centre(rect.min.y)},
                  .max = {first_centre(rect.max.x), first_centre(rect.max.y)},
                };
            }
            return {
              .min = {std::floor(rect.min.x), std::floor(rect.min.y)},
              .max = {std::ceil(rect.max.x), std::ceil(rect.max.y)},
            };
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
      glyph_page_ref glyphs,
      const text_effect *effect
    ) {
        if (rect.is_empty()) {
            return;
        }
        draw_data &out = *mOut;
        u16 effectIndex = 0;
        if (effect != nullptr) {
            // The gain counts target pixels, and the transform makes more or fewer of them (13.3).
            text_effect drawn = *effect;
            drawn.edgeGain = std::min(drawn.edgeGain * mTransform.magnification(), PAINT_MAX_EDGE_GAIN);
            effectIndex = effect_index(drawn);
        }
        glyphs.nearest = glyphs.nearest && mTransform.keeps_pixels();       // else its pixels come out uneven
        const u32 params = draw_vertex_params(effectIndex);
        const u32 base = static_cast<u32>(out.vertices.size());
        const math::vec2 topLeft = mTransform.apply(rect.min);
        const math::vec2 topRight = mTransform.apply({rect.max.x, rect.min.y});
        const math::vec2 bottomRight = mTransform.apply(rect.max);
        const math::vec2 bottomLeft = mTransform.apply({rect.min.x, rect.max.y});
        const math::vec2 uvTopRight = {uv.max.x, uv.min.y};
        const math::vec2 uvBottomLeft = {uv.min.x, uv.max.y};
        out.vertices.push_back({.position = topLeft, .uv = uv.min, .colour = colour, .params = params});
        out.vertices.push_back({.position = topRight, .uv = uvTopRight, .colour = colour, .params = params});
        out.vertices.push_back({.position = bottomRight, .uv = uv.max, .colour = colour, .params = params});
        out.vertices.push_back({.position = bottomLeft, .uv = uvBottomLeft, .colour = colour, .params = params});

        const u32 firstIndex = static_cast<u32>(out.indices.size());
        out.indices.insert(out.indices.end(), {base, base + 1, base + 2, base, base + 2, base + 3});

        if (!out.commands.empty()) {
            draw_command &last = out.commands.back();
            if (last.material == material && last.texture == texture && last.glyphs == glyphs && last.clip == mClip &&
                last.effect == effectIndex && last.firstIndex + last.indexCount == firstIndex) {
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
          .effect = effectIndex,
        });
    }

    u16 draw_writer::effect_index(const text_effect &effect) {
        // A frame has an effect for each size of SDF text it shows, a handful; past MAX_TEXT_EFFECTS the last one
        // stands in.
        std::vector<text_effect> &effects = mOut->effects;
        const auto found = std::ranges::find(effects, effect);
        if (found != effects.end()) {
            return static_cast<u16>(found - effects.begin());
        }
        if (effects.size() < MAX_TEXT_EFFECTS) {
            effects.push_back(effect);
        }
        return static_cast<u16>(effects.size() - 1);
    }

    math::rect snap_rect(const math::rect &rect) noexcept {
        return {
          .min = {std::round(rect.min.x), std::round(rect.min.y)},
          .max = {std::round(rect.max.x), std::round(rect.max.y)},
        };
    }

    u32 fade_colour(u32 colour, f32 opacity) noexcept {
        const f32 alpha = static_cast<f32>(colour >> 24) * std::clamp(opacity, 0.0f, 1.0f);
        return (colour & 0x00FFFFFFu) | (static_cast<u32>(std::lround(alpha)) << 24);
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // painter

    slider_track::slider_track(const math::rect &rect, const slider_spec &spec, f32 scale) noexcept {
        radius = std::min(rect.height() * 0.5f, rect.width() * 0.1f);
        knobHalfHeight = radius;
        trackHalfHeight = radius * 0.25f;
        start = rect.min.x + radius;
        travel = rect.width() - radius * 2.0f;
        left = start;
        right = start + travel;

        // Two units for the focus ring and three clear of it, even while unfocused.
        const f32 inset = 5.0f * scale;
        const f32 width = rect.width() - inset * 2.0f;
        const f32 height = rect.height() - inset * 2.0f;
        if ((!spec.knobWidth && !spec.trackHeight) || width <= 0.0f || height <= 0.0f) {
            return;
        }
        left = rect.min.x + inset;
        right = rect.max.x - inset;
        if (spec.trackHeight) {
            trackHalfHeight = std::min(*spec.trackHeight * scale, height) * 0.5f;
        }
        if (spec.knobWidth) {
            radius = std::min({*spec.knobWidth * scale * 0.5f, rect.width() * 0.1f, width * 0.5f});
            knobHalfHeight = height * 0.5f;
            start = left + radius;
            travel = width - radius * 2.0f;
        }
    }

    f32 slider_track::centre(const slider_spec &spec, f32 value) const noexcept {
        const f64 minimum = static_cast<f64>(spec.minimum);
        const f64 span = static_cast<f64>(spec.maximum) - minimum;
        return start + travel * static_cast<f32>((static_cast<f64>(value) - minimum) / span);
    }

    namespace {
        math::vec4 paint_linear_colour(const std::array<f32, 4> &value) noexcept {
            return {value[0], value[1], value[2], value[3]};
        }

        void paint_slider(
          const slider_spec &spec,
          f32 value,
          const math::rect &rect,
          f32 scale,
          const math::vec4 &fill,
          f32 opacity,
          draw_writer &writer
        ) {
            const slider_track track(rect, spec, scale);
            const f32 x = track.centre(spec, value);
            const f32 y = rect.min.y + rect.height() * 0.5f;
            // With just a track height, the old knob travel can reach beyond a short inset bar.
            const f32 split = std::clamp(x, track.left, track.right);
            const f32 half = track.trackHalfHeight;
            const u32 unfilled = spec.trackColour ? pack_display_colour(paint_linear_colour(*spec.trackColour)) :
              0xff50483fu;
            writer.solid({{split, y - half}, {track.right, y + half}}, fade_colour(unfilled, opacity));
            writer.solid({{track.left, y - half}, {split, y + half}}, fade_colour(pack_display_colour(fill), opacity));
            writer.solid(
              {{x - track.radius, y - track.knobHalfHeight}, {x + track.radius, y + track.knobHalfHeight}},
              fade_colour(0xffffffffu, opacity)
            );
        }
    }

    void painter::node_state::resolve(
      const program_node &node, const element &box, element_handle handle, const control_targets &controls
    ) {
        fill = box.colour;
        opacity = box.opacity;
        ring = 0;
        lightBorder = false;
        const bool button = node.type == node_type::BUTTON;
        if (!button && node.looks.empty()) {
            return;
        }
        const auto contains = [handle](const auto &items) {
            for (const auto &item : items) {
                if (item == handle) {
                    return true;
                }
            }
            return false;
        };
        const bool focused = button && enabled && contains(controls.focused);
        const bool hovered = button && controls.hovered == handle;
        const bool pressed = button && (controls.pressed == handle || contains(controls.held));
        const std::array<bool, static_cast<usize>(control_state::COUNT)> active = {
          true, hovered, focused, box.selected, pressed, !enabled
        };
        // Choose each authored property independently, irrespective of the order in the file.
        const auto property = [&](auto field) {
            const program_look *best = nullptr;
            for (const auto &look : node.looks) {
                if (active[static_cast<usize>(look.state)] && (look.*field) && (!best || look.state > best->state)) {
                    best = &look;
                }
            }
            return best;
        };
        if (!box.boundOpacity) {
            if (const auto *look = property(&program_look::opacity)) {
                opacity = *look->opacity;
            } else if (button && !enabled) {
                opacity *= 0.5f;
            }
        }
        if (!box.boundFill) {
            if (const auto *look = property(&program_look::fill)) {
                fill = paint_linear_colour(*look->fill);
            } else if (button && enabled && (pressed || box.selected || hovered || focused)) {
                const bool light = !node.slider && button_luminance(fill) >= LIGHT_BUTTON_LUMINANCE;
                if (pressed) {
                    const f32 factor = light ? 0.8f : 0.67f;
                    fill *= math::vec4(factor, factor, factor, 1.0f);
                } else if (box.selected) {
                    if (light) {
                        fill += (bright_button_fill(fill) - fill) * 0.33f;
                    }
                    fill = fill + (math::vec4(0.15f, 0.5f, 1.0f, fill.w) - fill) * 0.35f;
                } else if (light) {
                    fill = bright_button_fill(fill);
                    lightBorder = true;
                } else if (hovered) {
                    fill = fill + (math::vec4(1.0f, 1.0f, 1.0f, fill.w) - fill) * 0.18f;
                }
            }
        }
        if (focused) {
            if (const auto *look = property(&program_look::outline)) {
                ring = pack_display_colour(paint_linear_colour(*look->outline));
            } else {
                ring = button_luminance(fill) > 0.18f ? 0xff000000u : 0xffffffffu;
            }
        }
    }

    void painter::collect_hits(std::span<element_tree *const> trees, const paint_frame &frame, hit_list &hits) {
        hits.clear();
        if (frame.surface.is_empty()) {
            return;
        }
        for (const auto *tree : trees) {
            inherit(*tree, frame);
            const auto elements = tree->elements();
            for (usize index = 0; index < elements.size(); ++index) {
                const auto &state = mNodes[index];
                if (!state.shown) {
                    continue;
                }
                const auto rect = state.drawn(elements[index].rect);
                const auto showing = state.toSurface.bounds(rect).intersection(state.clip);
                if (!showing.is_empty()) {
                    const element_handle handle = tree->handle_of(static_cast<u16>(index));
                    hit_entry hit = {.rect = showing, .element = handle, .target = state.target};
                    if (tree->program()->nodes[index].slider || !state.toSurface.keeps_rectangles()) {
                        hit.shape = hit_shape{.rect = rect, .fromSurface = state.fromSurface};
                    }
                    hits.add(hit);
                }
            }
        }
    }

    void painter::paint(
      std::span<element_tree *const> trees,
      const paint_frame &frame,
      const paint_services &services,
      draw_data &out,
      hit_list &hits,
      bool reuseHits
    ) {
        out.clear();
        if (!reuseHits) {
            collect_hits(trees, frame, hits);
        }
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
            inherit(*tree, frame);
            const std::span<const element> elements = tree->elements();
            for (usize index = 0; index < elements.size(); ++index) {
                const node_state &state = mNodes[index];
                if (state.shown && elements[index].type == node_type::LABEL) {
                    if (!state.shows_text()) {
                        mRuns.push_back({});
                        continue;
                    }
                    // Its own clip cuts its text. The clip goes back to where the text is laid out.
                    const math::vec2 shift = state.text_shift(elements[index].inner);
                    const math::rect clip = state.fromSurface.bounds(state.childClip).translated(-shift);
                    const paint_frame clipped = {
                      .surface = clip,
                      .scale = tree->laid_out_scale(),
                      .target = frame.target,
                    };
                    const math::rect rect = snap_rect(elements[index].inner);
                    const program_node &node = tree->program()->nodes[index];
                    const f32 width = elements[index].inner.width();
                    mRuns.push_back(look_up_label(elements[index], node, rect, width, clipped, services, mGlyphs));
                    mRuns.back().colour = fade_colour(mRuns.back().colour, state.opacity);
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
            inherit(*tree, frame);
            const std::span<const element> elements = tree->elements();
            for (usize index = 0; index < elements.size(); ++index) {
                const node_state &state = mNodes[index];
                if (!state.shown) {
                    continue;
                }
                const element &painted = elements[index];
                const math::rect rect = state.drawn(painted.rect);
                const math::rect showing = state.toSurface.bounds(rect).intersection(state.clip);
                writer.set_transform(state.toSurface);
                writer.set_clip(painted.type == node_type::LABEL ? state.childClip : state.clip);
                switch (painted.type) {
                    case node_type::PANEL:
                    case node_type::BUTTON:
                        if (!showing.is_empty()) {
                            if (const auto &spec = tree->program()->nodes[index].slider) {
                                paint_slider(
                                  *spec, painted.sliderValue, rect, tree->laid_out_scale(),
                                  state.fill, state.opacity, writer
                                );
                            } else {
                                paint_box(state.fill, rect, state.opacity, writer);
                            }
                        }
                        break;
                    case node_type::IMAGE:
                        if (!showing.is_empty()) {
                            const program_node &node = tree->program()->nodes[index];
                            const math::rect inner = state.drawn(painted.inner);
                            paint_image(painted, node, inner, tree->laid_out_scale(), state.opacity, writer);
                        }
                        break;
                    case node_type::LABEL:
                        if (!state.snaps) {
                            const affine_2d shift = {.origin = state.text_shift(painted.inner)};
                            writer.set_transform(state.toSurface.after(shift));
                        }
                        draw_label(mRuns[nextRun], mGlyphs, writer);
                        ++nextRun;
                        break;
                }
            }
            // Draw after the button's contents. Two players on one stop share the same outline.
            for (usize index = 0; index < elements.size(); ++index) {
                const auto &state = mNodes[index];
                if (!state.shown || (!state.ring && !state.lightBorder) || state.opacity <= 0.0f) {
                    continue;
                }
                const math::rect rect = state.drawn(elements[index].rect);
                const auto a = rect.min;
                const auto b = rect.max;
                writer.set_transform(state.toSurface);
                writer.set_clip(state.clip);
                const auto outline = [&](f32 units, u32 colour) {
                    const f32 width = std::min({
                      units * tree->laid_out_scale(), rect.width() * 0.5f, rect.height() * 0.5f
                    });
                    writer.solid({a, {b.x, a.y + width}}, colour);
                    writer.solid({{a.x, b.y - width}, b}, colour);
                    writer.solid({{a.x, a.y + width}, {a.x + width, b.y - width}}, colour);
                    writer.solid({{b.x - width, a.y + width}, {b.x, b.y - width}}, colour);
                };
                if (state.lightBorder) {
                    const u32 border = pack_display_colour({0.270f, 0.423f, 0.591f, state.fill.w});
                    const u32 faded = fade_colour(border, state.opacity);
                    if ((faded >> 24) != 0) {
                        outline(3.0f, faded);
                    }
                }
                if (state.ring) {
                    outline(2.0f, fade_colour(state.ring, state.opacity));
                }
            }
            tree->finish_paint();
        }
    }

    void painter::find_looked_up(const element_tree &tree, const paint_frame &frame, std::vector<u8> &out) {
        inherit(tree, frame);
        const std::span<const element> elements = tree.elements();
        out.resize(elements.size());
        for (usize index = 0; index < elements.size(); ++index) {
            out[index] = elements[index].type == node_type::LABEL && mNodes[index].shows_text() ? 1 : 0;
        }
    }

    void painter::inherit(const element_tree &tree, const paint_frame &frame) {
        const std::span<const element> elements = tree.elements();
        const node_state outside = {
          .childClip = frame.surface.intersection(snap_rect(tree.laid_out_root())),
          .bleedClip = frame.surface,
          .shown = true,
          .enabled = true,
        };
        mNodes.resize(elements.size());
        for (usize index = 0; index < elements.size(); ++index) {
            const program_node &node = tree.program()->nodes[index];
            const node_state above = node.parent == PROGRAM_NONE ? outside : mNodes[node.parent];
            node_state &state = mNodes[index];
            state.composed = above.composed;
            state.toSurface = above.toSurface;
            state.fromSurface = above.fromSurface;
            state.snaps = above.snaps;
            state.shown = above.shown && elements[index].visible;
            if (state.shown && node.transform != render_transform{}) {
                const math::rect &rect = elements[index].rect;
                const f32 scale = tree.laid_out_scale();
                affine_2d applied = element_transform(node.transform, node.pivot, rect, scale);
                if (above.snaps && applied.keeps_pixels()) {
                    // About its pivot as it is drawn, so that a mirrored rectangle covers its own snapped pixels.
                    applied = element_transform(node.transform, node.pivot, snap_rect(rect), scale);
                }
                state.composed = above.composed.after(applied).with_whole_steps();
                state.snaps = state.composed.keeps_pixels();
                state.toSurface = state.composed;
                if (state.snaps) {
                    state.toSurface.origin = {
                      std::round(state.composed.origin.x),
                      std::round(state.composed.origin.y)
                    };
                }
                const std::optional<affine_2d> back = state.toSurface.inverse();
                state.shown = back.has_value();         // flat: nothing of it or its children can be seen
                state.fromSurface = back.value_or(affine_2d{});
            }
            state.enabled = above.enabled && elements[index].enabled;
            state.resolve(node, elements[index], tree.handle_of(static_cast<u16>(index)), frame.controls);
            state.opacity *= above.opacity;
            state.clip = bleeds(tree.program()->nodes, node) ? above.bleedClip : above.childClip;
            state.childClip = state.clip;
            state.bleedClip = above.bleedClip;
            if (node.clip || node.container.kind == container_kind::SCROLL_VIEW) {
                const math::rect drawn = state.toSurface.bounds(state.drawn(elements[index].rect));
                const math::rect own = paint_clip(drawn, state.toSurface.keeps_rectangles());
                state.childClip = state.clip.intersection(own);
                state.bleedClip = above.bleedClip.intersection(own);
            }
            state.target = button_takes_pointer(elements[index], state.shown, state.enabled)
              ? tree.handle_of(static_cast<u16>(index))
              : above.target;
        }
    }
}
