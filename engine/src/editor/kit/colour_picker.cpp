#include "conjure/editor/kit/colour_picker.h"

#include "conjure/editor/kit/controls.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/popups.h"
#include "editor/kit/edit_session.h"
#include "editor/kit/widget_look.h"

#include "conjure/core/assert.h"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <optional>
#include <span>
#include <string>
#include <system_error>
#include <utility>

// The colour picker (colour_picker.h, docs/design/04b_editor_widget_kit.md 3.16.4): the colour model, the checkerboard
// and the picker itself. The gradient stop editor is in gradient_stops.cpp.

namespace conjure::editor::kit {

    namespace {
        constexpr std::string_view AREA_KEY = "area";
        constexpr std::string_view HUE_KEY = "hue";
        constexpr std::string_view ALPHA_KEY = "alpha";
        constexpr std::string_view BEFORE_KEY = "before";
        constexpr std::string_view NOW_KEY = "now";
        constexpr std::string_view HEX_KEY = "hex";
        constexpr std::string_view CHANNELS_KEY = "channels";

        // The picker's state in its window's storage, under the picker's key: the hue, saturation and value it shows,
        // the intensity of an HDR colour, the colour they were taken from (to notice a change made elsewhere), and the
        // drag in progress (its surface, the colour it started from, whether it moved the colour yet).
        constexpr std::string_view KNOWN_STATE = "state.known";
        constexpr std::array<std::string_view, 3> HSV_STATE = {"state.h", "state.s", "state.v"};
        constexpr std::string_view INTENSITY_STATE = "state.k";
        constexpr std::array<std::string_view, 3> SEEN_STATE = {"state.r", "state.g", "state.b"};
        constexpr std::string_view MOVED_STATE = "drag.moved";
        constexpr std::array<std::string_view, 4> DRAG_START_STATE = {"drag.r", "drag.g", "drag.b", "drag.a"};
        constexpr std::array<std::string_view, 3> DRAG_HSV_STATE = {"drag.h", "drag.s", "drag.v"};
        constexpr std::string_view DRAG_INTENSITY_STATE = "drag.k";

        // "Intensity " and two numbers of at most two decimals with an arrow between: far within it.
        constexpr usize INTENSITY_TEXT_SIZE = 64;

        [[nodiscard]] f32 px(f32 base, const token_set &tokens) noexcept {
            return std::round(base * tokens.scale);
        }

        [[nodiscard]] f32 unit(f32 value) noexcept {
            return std::isnan(value) ? 0.0f : std::clamp(value, 0.0f, 1.0f);
        }

        [[nodiscard]] u8 to_byte(f32 share) noexcept {
            return static_cast<u8>(std::lround(unit(share) * 255.0f));
        }

        /// <summary>
        /// The colour a picker works on, in the value's own units: 0 to 255 for an 8-bit colour (whole numbers), as
        /// stored for float channels. 'alpha' is whether its alpha is edited.
        /// </summary>
        struct picker_model {
            std::array<f32, 4> value = {};
            usize channels = 4;
            bool bytes = true;
            bool hdr = false;
            bool alpha = true;

            /// <summary>
            /// The units of one: 255 for bytes, 1 for floats.
            /// </summary>
            [[nodiscard]] f32 scale() const noexcept {
                return bytes ? 255.0f : 1.0f;
            }

            /// <summary>
            /// Writes a channel from a share of one (0 to 1 of the value's units, times an HDR intensity), whole for
            /// bytes.
            /// </summary>
            void set(usize index, f32 share) noexcept {
                const f32 scaled = share * scale();
                value[index] = bytes ? std::round(std::clamp(scaled, 0.0f, 255.0f)) : scaled;
            }
        };

        /// <summary>
        /// What the picker shows of a colour: its hue, saturation and value, an HDR colour's intensity (its largest
        /// channel past 1; 1 otherwise) and the channels they were taken from.
        /// </summary>
        struct picker_state {
            hsv_colour hsv = {};
            f32 intensity = 1.0f;
            std::array<f32, 3> seen = {};
            bool known = false;
        };

        [[nodiscard]] picker_state read_picker_state() {
            picker_state state = {};
            state.known = stored_bool(KNOWN_STATE, false);
            state.hsv = hsv_colour{stored_f32(HSV_STATE[0]), stored_f32(HSV_STATE[1]), stored_f32(HSV_STATE[2])};
            state.intensity = stored_f32(INTENSITY_STATE, 1.0f);
            for (usize index = 0; index < 3; ++index) {
                state.seen[index] = stored_f32(SEEN_STATE[index]);
            }
            return state;
        }

        void write_picker_state(const picker_state &state) {
            store_bool(KNOWN_STATE, state.known);
            store_f32(HSV_STATE[0], state.hsv.h);
            store_f32(HSV_STATE[1], state.hsv.s);
            store_f32(HSV_STATE[2], state.hsv.v);
            store_f32(INTENSITY_STATE, state.intensity);
            for (usize index = 0; index < 3; ++index) {
                store_f32(SEEN_STATE[index], state.seen[index]);
            }
        }

        /// <summary>
        /// Two channels alike: equal, or both not a number (a NaN channel compares unequal to itself).
        /// </summary>
        [[nodiscard]] bool same(f32 left, f32 right) noexcept {
            return left == right || (std::isnan(left) && std::isnan(right));
        }

        [[nodiscard]] bool same_colour(const std::array<f32, 4> &left, const std::array<f32, 4> &right) noexcept {
            return same(left[0], right[0]) && same(left[1], right[1]) && same(left[2], right[2]) &&
              same(left[3], right[3]);
        }

        [[nodiscard]] bool same_channels(const std::array<f32, 3> &seen, const picker_model &model) noexcept {
            return same(seen[0], model.value[0]) && same(seen[1], model.value[1]) && same(seen[2], model.value[2]);
        }

        /// <summary>
        /// Takes the hue, saturation and value from the model's colour when it is not the one the state was taken from
        /// (the first frame, or a change made by a field, an undo or an agent): a grey keeps the hue shown, black the
        /// hue and the saturation, so a drag through them never loses its place. An HDR colour's intensity is its
        /// largest channel past 1.
        /// </summary>
        void sync(picker_state &state, const picker_model &model) noexcept {
            if (state.known && same_channels(state.seen, model)) {
                return;
            }
            f32 largest = 1.0f;
            if (model.hdr && !model.bytes) {
                for (usize index = 0; index < 3; ++index) {
                    if (std::isfinite(model.value[index])) {
                        largest = std::max(largest, model.value[index]);
                    }
                }
            }
            const f32 divisor = model.scale() * largest;
            const hsv_colour taken = to_hsv(
              model.value[0] / divisor,
              model.value[1] / divisor,
              model.value[2] / divisor
            );
            hsv_colour shown = taken;
            if (state.known && (taken.s <= 0.0f || taken.v <= 0.0f)) {
                shown.h = state.hsv.h;
            }
            if (state.known && taken.v <= 0.0f) {
                shown.s = state.hsv.s;
            }
            state.hsv = shown;
            state.intensity = largest;
            state.seen = {model.value[0], model.value[1], model.value[2]};
            state.known = true;
        }

        /// <summary>
        /// Writes the state's hue, saturation and value (at its intensity) into the model, and notes the channels as
        /// the ones the state shows.
        /// </summary>
        void apply_hsv(picker_state &state, picker_model &model) noexcept {
            const math::vec3 rgb = to_rgb(state.hsv);
            const std::array<f32, 3> shares = {rgb.x, rgb.y, rgb.z};
            const f32 intensity = model.bytes ? 1.0f : state.intensity;
            for (usize index = 0; index < 3; ++index) {
                const f32 share = shares[index] * intensity;
                const f32 scaled = share * model.scale();
                model.value[index] = model.bytes ? std::round(std::clamp(scaled, 0.0f, 255.0f)) : scaled;
            }
            state.seen = {model.value[0], model.value[1], model.value[2]};
        }

        /// <summary>
        /// The colour as 8-bit sRGB: a byte colour as it is, float channels clamped to 0 to 1 (alpha 255 without a
        /// fourth), an HDR colour at its hue (shown_hdr_colour: divided by its intensity, so a chip or the alpha strip
        /// never shows an intensity change as a change of hue).
        /// </summary>
        [[nodiscard]] theme_colour shown(const picker_model &model) noexcept {
            if (model.bytes) {
                return theme_colour{
                  static_cast<u8>(model.value[0]),
                  static_cast<u8>(model.value[1]),
                  static_cast<u8>(model.value[2]),
                  static_cast<u8>(model.value[3]),
                };
            }
            const std::array<f32, 4> channels = model.value;
            const std::span<const f32> used(channels.data(), model.channels);
            return model.hdr ? shown_hdr_colour(used) : shown_colour(used);
        }

        /// <summary>
        /// The text a picker's hex field edits, one string for every picker (they are drawn one after another, main
        /// thread only, as every kit function), its memory kept between frames.
        /// </summary>
        [[nodiscard]] std::string &hex_scratch() {
            static std::string sText = {};
            return sText;
        }

        /// <summary>
        /// The most points of a rounded rectangle's outline as ImGui paths it (a quarter arc takes a few, a large one
        /// a few dozen); a longer outline leaves the checkerboard's squares uncut.
        /// </summary>
        constexpr usize MOST_OUTLINE_POINTS = 160;

        using outline_points = std::array<ImVec2, MOST_OUTLINE_POINTS>;

        [[nodiscard]] ImVec2 to_im(const math::vec2 &point) noexcept {
            return ImVec2(point.x, point.y);
        }

        /// <summary>
        /// ImGui's rounding flags of the kit's corners (the painter's own mapping).
        /// </summary>
        [[nodiscard]] ImDrawFlags draw_flags_of(corner_flags corners) noexcept {
            constexpr std::array<std::pair<corner_flags, ImDrawFlags>, 4> CORNERS = {{
                {corner_flags::TOP_LEFT, ImDrawFlags_RoundCornersTopLeft},
                {corner_flags::TOP_RIGHT, ImDrawFlags_RoundCornersTopRight},
                {corner_flags::BOTTOM_LEFT, ImDrawFlags_RoundCornersBottomLeft},
                {corner_flags::BOTTOM_RIGHT, ImDrawFlags_RoundCornersBottomRight},
            }};
            ImDrawFlags flags = ImDrawFlags_None;
            for (const auto &[corner, flag] : CORNERS) {
                if (has_flag(corners, corner)) {
                    flags |= flag;
                }
            }
            return flags == ImDrawFlags_None ? ImDrawFlags_RoundCornersNone : flags;
        }

        /// <summary>
        /// True when 'square' reaches into a rounded corner of 'shape': the radius by the radius at a corner 'corners'
        /// rounds.
        /// </summary>
        [[nodiscard]] bool in_rounded_corner(
          const rect &square,
          const rect &shape,
          f32 radius,
          corner_flags corners
        ) noexcept {
            const bool left = square.min.x < shape.min.x + radius;
            const bool right = square.max.x > shape.max.x - radius;
            const bool top = square.min.y < shape.min.y + radius;
            const bool bottom = square.max.y > shape.max.y - radius;
            return (top && left && has_flag(corners, corner_flags::TOP_LEFT)) ||
              (top && right && has_flag(corners, corner_flags::TOP_RIGHT)) ||
              (bottom && left && has_flag(corners, corner_flags::BOTTOM_LEFT)) ||
              (bottom && right && has_flag(corners, corner_flags::BOTTOM_RIGHT));
        }

        /// <summary>
        /// Cuts the convex polygon in the first 'count' points of 'polygon' to the inside of the convex outline 'shape'
        /// (its first 'shapeCount' points; Sutherland and Hodgman's clipping, one outline edge at a time) and returns
        /// the polygon's new count. 'inside' is a point inside the outline, which tells which side of an edge is in.
        /// </summary>
        [[nodiscard]] usize clip_to_outline(
          const outline_points &shape,
          usize shapeCount,
          const ImVec2 &inside,
          outline_points &polygon,
          usize count
        ) noexcept {
            outline_points input = {};
            for (usize edge = 0; edge < shapeCount && count > 0; ++edge) {
                const ImVec2 from = shape[edge];
                const ImVec2 to = shape[(edge + 1) % shapeCount];
                const auto side = [&from, &to](const ImVec2 &point) noexcept {
                    return (to.x - from.x) * (point.y - from.y) - (to.y - from.y) * (point.x - from.x);
                };
                const f32 reference = side(inside);
                if (reference == 0.0f) {
                    // A degenerate edge (two points at one place) cuts nothing.
                    continue;
                }
                std::copy_n(polygon.begin(), count, input.begin());
                const usize inputCount = count;
                count = 0;
                for (usize index = 0; index < inputCount; ++index) {
                    const ImVec2 current = input[index];
                    const ImVec2 next = input[(index + 1) % inputCount];
                    const f32 currentSide = side(current) * reference;
                    const f32 nextSide = side(next) * reference;
                    if (currentSide >= 0.0f && count < polygon.size()) {
                        polygon[count] = current;
                        ++count;
                    }
                    if ((currentSide >= 0.0f) != (nextSide >= 0.0f) && count < polygon.size()) {
                        const f32 share = currentSide / (currentSide - nextSide);
                        polygon[count] = ImVec2(
                          current.x + (next.x - current.x) * share,
                          current.y + (next.y - current.y) * share
                        );
                        ++count;
                    }
                }
            }
            return count;
        }

        [[nodiscard]] theme_colour with_alpha(theme_colour colour, u8 alpha) noexcept {
            colour.a = alpha;
            return colour;
        }

        /// <summary>
        /// The options of a picker's surfaces (the area, the strips): pressed when the button goes down, so a click
        /// alone sets the colour there, and left out of keyboard navigation, which the hex and channel fields take.
        /// </summary>
        [[nodiscard]] widget_options surface_options() noexcept {
            widget_options options = {};
            options.kind = widget_kind::COLOUR_SLIDER;
            options.focusable = false;
            options.pressOnClick = true;
            return options;
        }

        /// <summary>
        /// The pointer as a share of 'area' across and down, each held to 0 to 1.
        /// </summary>
        [[nodiscard]] math::vec2 pointer_share(const rect &area) noexcept {
            const ImVec2 mouse = ImGui::GetIO().MousePos;
            const f32 across = area.width() > 0.0f ? (mouse.x - area.min.x) / area.width() : 0.0f;
            const f32 down = area.height() > 0.0f ? (mouse.y - area.min.y) / area.height() : 0.0f;
            return math::vec2(unit(across), unit(down));
        }

        /// <summary>
        /// One surface's drag as one edit, as a number field's drag: 'apply' writes the colour for the pointer's share
        /// of 'travel' (the surface, or where the area's handle travels in it) each frame it is held ('started' with
        /// the first change, 'changed' each frame it changes the colour); the release ends it committed, or cancelled
        /// where it ended as it started; Escape (which lets go of the surface) puts back the colour and the state it
        /// started from and ends it cancelled.
        /// </summary>
        template <typename ApplyType>
        [[nodiscard]] edit_result drag_surface(
          const widget_scope &item,
          const rect &travel,
          std::string_view dragKey,
          picker_model &model,
          picker_state &state,
          ApplyType &&apply
        ) {
            edit_result result = {};
            const bool dragging = stored_bool(dragKey, false);
            if (item.held() && !item.disabled()) {
                if (!dragging) {
                    store_bool(dragKey, true);
                    store_bool(MOVED_STATE, false);
                    for (usize index = 0; index < 4; ++index) {
                        store_f32(DRAG_START_STATE[index], model.value[index]);
                    }
                    store_f32(DRAG_HSV_STATE[0], state.hsv.h);
                    store_f32(DRAG_HSV_STATE[1], state.hsv.s);
                    store_f32(DRAG_HSV_STATE[2], state.hsv.v);
                    store_f32(DRAG_INTENSITY_STATE, state.intensity);
                }
                const std::array<f32, 4> before = model.value;
                apply(pointer_share(travel));
                if (!same_colour(model.value, before)) {
                    result.changed = true;
                    if (!stored_bool(MOVED_STATE, false)) {
                        result.started = true;
                        store_bool(MOVED_STATE, true);
                    }
                    item.kit().edits().report_drag(result.started);
                }
                return result;
            }
            if (!dragging) {
                return result;
            }
            store_bool(dragKey, false);
            const bool moved = stored_bool(MOVED_STATE, false);
            store_bool(MOVED_STATE, false);
            if (!moved) {
                return result;
            }
            std::array<f32, 4> start = {};
            for (usize index = 0; index < 4; ++index) {
                start[index] = stored_f32(DRAG_START_STATE[index]);
            }
            if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
                model.value = start;
                state.hsv = hsv_colour{
                  stored_f32(DRAG_HSV_STATE[0]),
                  stored_f32(DRAG_HSV_STATE[1]),
                  stored_f32(DRAG_HSV_STATE[2]),
                };
                state.intensity = stored_f32(DRAG_INTENSITY_STATE, 1.0f);
                state.seen = {model.value[0], model.value[1], model.value[2]};
                item.kit().edits().report_drag(false);
                result.changed = true;
                result.cancelled = true;
                return result;
            }
            result.committed = !same_colour(model.value, start);
            result.cancelled = !result.committed;
            return result;
        }

        /// <summary>
        /// A strip's or the area's edge.
        /// </summary>
        void paint_edge(const painter &paint, const rect &area) {
            paint.stroke(area, colour_token::CONTROL_LINE);
        }

        /// <summary>
        /// A strip's handle at 'share' of its width: a bar a little taller than the strip in strong, inside a panel
        /// edge, so it shows on any colour under it.
        /// </summary>
        void paint_strip_handle(const painter &paint, const rect &strip, f32 share, const token_set &tokens) {
            const f32 half = std::max(1.0f, std::round(PICKER_HANDLE * 0.25f * tokens.scale));
            const f32 line = tokens.px(metric::LINE_WIDTH);
            const f32 x = std::round(strip.min.x + strip.width() * unit(share));
            const rect inner{math::vec2(x - half, strip.min.y - line), math::vec2(x + half, strip.max.y + line)};
            paint.fill(inner.inset(-line, -line), colour_token::PANEL, line * 2.0f);
            paint.fill(inner, colour_token::STRONG, line);
        }

        /// <summary>
        /// Where the area's handle centre travels: the area inset by the handle's outer radius (its panel ring's), so
        /// the whole handle stays inside the area at every saturation and value. Centred on the area's edge, it rode
        /// half outside at value 1, over what lies above the picker (the v10 images). A pointer maps onto the same
        /// rectangle, so the handle stays under it.
        /// </summary>
        [[nodiscard]] rect handle_travel(const rect &area, const token_set &tokens) noexcept {
            const f32 reach = std::round((px(PICKER_HANDLE, tokens) + tokens.px(metric::LINE_WIDTH) * 2.0f) * 0.5f);
            return area.inset(std::min(reach, area.width() * 0.5f), std::min(reach, area.height() * 0.5f));
        }

        /// <summary>
        /// The area's handle at the colour's saturation (across) and value (up) in the area's handle_travel: rings of
        /// strong between panel rings, so it shows on any colour under it.
        /// </summary>
        void paint_area_handle(const painter &paint, const rect &area, const hsv_colour &hsv, const token_set &tokens) {
            const f32 size = px(PICKER_HANDLE, tokens);
            const f32 line = tokens.px(metric::LINE_WIDTH);
            const rect travel = handle_travel(area, tokens);
            const math::vec2 centre(
              std::round(travel.min.x + travel.width() * unit(hsv.s)),
              std::round(travel.min.y + travel.height() * (1.0f - unit(hsv.v)))
            );
            paint.circle(centre, size + line * 2.0f, colour_token::PANEL, line);
            paint.circle(centre, size, colour_token::STRONG, line * 2.0f);
            paint.circle(centre, size - line * 4.0f, colour_token::PANEL, line);
        }

        /// <summary>
        /// A chip of a colour: the checkerboard under a translucent one, the colour, a controlLine edge (faint under
        /// the pointer, accent held, for the before chip, which presses), rounded on 'corners'.
        /// </summary>
        void paint_chip(
          const painter &paint,
          const rect &area,
          const theme_colour &colour,
          colour_token line,
          corner_flags corners,
          const token_set &tokens
        ) {
            const f32 radius = tokens.px(metric::RADIUS_FIELD);
            if (colour.a < 255) {
                paint_checkerboard(paint, area, radius, corners);
            }
            paint.fill_colour(area, colour, radius, corners);
            paint.stroke(area, line, radius, 0.0f, corners);
        }

        /// <summary>
        /// The hue strip's six bands, red to red through yellow, green, cyan, blue and magenta.
        /// </summary>
        void paint_hue_strip(const painter &paint, const rect &strip) {
            constexpr usize BANDS = 6;
            for (usize band = 0; band < BANDS; ++band) {
                const f32 from = static_cast<f32>(band) / static_cast<f32>(BANDS);
                const f32 to = static_cast<f32>(band + 1) / static_cast<f32>(BANDS);
                const math::vec3 left = to_rgb(hsv_colour{from, 1.0f, 1.0f});
                const math::vec3 right = to_rgb(hsv_colour{band + 1 == BANDS ? 0.0f : to, 1.0f, 1.0f});
                const theme_colour leftColour{to_byte(left.x), to_byte(left.y), to_byte(left.z), 255};
                const theme_colour rightColour{to_byte(right.x), to_byte(right.y), to_byte(right.z), 255};
                const rect area{
                  math::vec2(strip.min.x + strip.width() * from, strip.min.y),
                  math::vec2(strip.min.x + strip.width() * to, strip.max.y),
                };
                paint.fill_gradient(area, leftColour, rightColour, rightColour, leftColour);
            }
        }

        /// <summary>
        /// The before chip's edge for its state: the field rule's (faint under the pointer, accent held).
        /// </summary>
        [[nodiscard]] colour_token chip_line(const widget_scope &item) noexcept {
            if (item.disabled()) {
                return colour_token::DISABLED_LINE;
            }
            return detail::field_line(item.look(), false, false, false);
        }

        /// <summary>
        /// The picker over a model: its surfaces, chips, hex and channels at 'parts', in its window and id scope.
        /// 'before' is the colour before the edit in the model's units (nullopt: no before chip).
        /// </summary>
        [[nodiscard]] edit_result run_picker(
          widget_scope &frame,
          const colour_picker_parts &parts,
          picker_model &model,
          const std::optional<std::array<f32, 4>> &before
        ) {
            kit_context &kit = frame.kit();
            const token_set &tokens = kit.tokens();
            edit_result result = {};
            picker_state state = read_picker_state();
            sync(state, model);
            const painter paint = frame.paint();
            const bool visible = frame.visible();

            // The saturation and value area under the hue.
            {
                widget_scope area(AREA_KEY, parts.area, surface_options());
                // A surface the pointer picks a point on and drags across, as the hue and alpha strips are: the arrow,
                // not the hand of a control a click acts on, and the forbidden sign while disabled (#331).
                detail::pointer_cursor(area, false);
                kit.record().append_text(area.record_index(), "Saturation and value");
                const rect travel = handle_travel(parts.area, tokens);
                const auto pick = [&](const math::vec2 &share) {
                    state.hsv.s = share.x;
                    state.hsv.v = 1.0f - share.y;
                    apply_hsv(state, model);
                };
                const edit_result dragged = drag_surface(area, travel, AREA_KEY, model, state, pick);
                detail::join_results(result, dragged);
                area.describe(colour_token::CLEAR, colour_token::CONTROL_LINE, colour_token::STRONG, type_role::BODY);
                if (visible) {
                    const math::vec3 pure = to_rgb(hsv_colour{state.hsv.h, 1.0f, 1.0f});
                    const theme_colour hue{to_byte(pure.x), to_byte(pure.y), to_byte(pure.z), 255};
                    const theme_colour white{255, 255, 255, 255};
                    const theme_colour clear{0, 0, 0, 0};
                    const theme_colour black{0, 0, 0, 255};
                    paint.fill_gradient(parts.area, white, hue, hue, white);
                    paint.fill_gradient(parts.area, clear, clear, black, black);
                    paint_edge(paint, parts.area);
                    paint_area_handle(paint, parts.area, state.hsv, tokens);
                }
            }

            // The hue strip.
            {
                widget_scope strip(HUE_KEY, parts.hue, surface_options());
                detail::pointer_cursor(strip, false);
                kit.record().append_text(strip.record_index(), "Hue");
                const auto pick = [&](const math::vec2 &share) {
                    state.hsv.h = share.x;
                    apply_hsv(state, model);
                };
                const edit_result dragged = drag_surface(strip, parts.hue, HUE_KEY, model, state, pick);
                detail::join_results(result, dragged);
                strip.describe(colour_token::CLEAR, colour_token::CONTROL_LINE, colour_token::STRONG, type_role::BODY);
                if (visible) {
                    paint_hue_strip(paint, parts.hue);
                    paint_edge(paint, parts.hue);
                    paint_strip_handle(paint, parts.hue, state.hsv.h, tokens);
                }
            }

            // The alpha strip.
            if (model.alpha && !parts.alpha.empty()) {
                widget_scope strip(ALPHA_KEY, parts.alpha, surface_options());
                detail::pointer_cursor(strip, false);
                kit.record().append_text(strip.record_index(), "Alpha");
                const auto pick = [&](const math::vec2 &share) {
                    model.set(3, share.x);
                };
                const edit_result dragged = drag_surface(strip, parts.alpha, ALPHA_KEY, model, state, pick);
                detail::join_results(result, dragged);
                strip.describe(colour_token::CLEAR, colour_token::CONTROL_LINE, colour_token::STRONG, type_role::BODY);
                if (visible) {
                    const theme_colour colour = shown(model);
                    paint_checkerboard(paint, parts.alpha);
                    paint.fill_gradient(
                      parts.alpha,
                      with_alpha(colour, 0),
                      with_alpha(colour, 255),
                      with_alpha(colour, 255),
                      with_alpha(colour, 0)
                    );
                    paint_edge(paint, parts.alpha);
                    paint_strip_handle(paint, parts.alpha, model.value[3] / model.scale(), tokens);
                }
            }

            // The before chip (a press puts it back) and the colour now.
            if (before.has_value() && !parts.before.empty()) {
                widget_options options = detail::options_of(widget_kind::BUTTON);
                widget_scope chip(BEFORE_KEY, parts.before, options);
                detail::pointer_cursor(chip);
                kit.record().append_text(chip.record_index(), "Before");
                if (chip.pressed() && !chip.disabled()) {
                    std::array<f32, 4> restored = *before;
                    if (!model.alpha) {
                        restored[3] = model.value[3];
                    }
                    if (!same_colour(restored, model.value)) {
                        model.value = restored;
                        result.started = true;
                        result.changed = true;
                        result.committed = true;
                    }
                }
                picker_model past = model;
                past.value = *before;
                const colour_token line = chip_line(chip);
                chip.describe(colour_token::CLEAR, line, colour_token::CLEAR, type_role::BODY);
                if (visible) {
                    paint_chip(paint, parts.before, shown(past), line, corner_flags::LEFT, tokens);
                    detail::focus_ring(paint, chip.look(), parts.before, tokens.px(metric::RADIUS_FIELD));
                }
                (void) tooltip("Put back the colour from before");
            }
            {
                widget_scope chip(NOW_KEY, parts.now, detail::options_of(widget_kind::CUSTOM, true));
                kit.record().append_text(chip.record_index(), "Now");
                chip.describe(colour_token::CLEAR, colour_token::CONTROL_LINE, colour_token::CLEAR, type_role::BODY);
                if (visible) {
                    const corner_flags corners = before.has_value() ? corner_flags::RIGHT : corner_flags::ALL;
                    paint_chip(paint, parts.now, shown(model), colour_token::CONTROL_LINE, corners, tokens);
                }
            }

            // The hex: the colour as 8-bit sRGB ("#rrggbbaa" while translucent); a commit that parses writes it.
            if (!parts.hex.empty()) {
                // At most "#rrggbbaa", in the one string every picker reuses, so steady frames allocate nothing
                // (theme's to_string formats through std::format, which reserves on the heap, and a new string
                // allocates its debug proxy in Debug builds).
                std::array<char, detail::HEX_TEXT_SIZE> text = {};
                std::string &hex = hex_scratch();
                hex.assign(detail::hex_text(shown(model), text));
                text_field_props props = {};
                props.role = type_role::MONO;
                edit_result typed = text_field(HEX_KEY, hex, props, parts.hex);
                if (typed.committed) {
                    const std::optional<theme_colour> parsed = parse_theme_colour(hex);
                    if (parsed.has_value()) {
                        model.value[0] = model.bytes ? parsed->r : static_cast<f32>(parsed->r) / 255.0f;
                        model.value[1] = model.bytes ? parsed->g : static_cast<f32>(parsed->g) / 255.0f;
                        model.value[2] = model.bytes ? parsed->b : static_cast<f32>(parsed->b) / 255.0f;
                        if (model.alpha) {
                            model.value[3] = model.bytes ? parsed->a : static_cast<f32>(parsed->a) / 255.0f;
                        }
                    } else {
                        // Text that is no colour leaves the value as it was.
                        typed.committed = false;
                        typed.cancelled = true;
                    }
                }
                detail::join_results(result, typed);
            }

            // An HDR colour's intensity where the hex would be: its chips show it at its hue (shown_hdr_colour), so
            // (2.4, 1.2, 0.36) and (1, 0.5, 0.15) are one chip, and this says which is brighter (the v11 images).
            if (!parts.intensity.empty() && model.hdr && !model.bytes) {
                std::array<char, INTENSITY_TEXT_SIZE> text = {};
                const std::span<const f32> now(model.value.data(), 3);
                std::optional<f32> was = std::nullopt;
                if (before.has_value()) {
                    was = hdr_intensity(std::span<const f32>(before->data(), 3));
                }
                const std::string_view shown = intensity_text(hdr_intensity(now), was, text);
                label({shown, type_role::BODY, colour_token::MUTED}, parts.intensity);
            }

            // The channels: whole numbers 0 to 255, or floats (unclamped for an HDR colour), written live as dragged.
            {
                const usize count = model.alpha ? model.channels : 3;
                std::array<f32, 4> channels = model.value;
                vector_field_props props = {};
                props.tags = vector_tags::CHANNELS;
                if (model.bytes) {
                    props.number.speed = 1.0;
                    props.number.minimum = 0.0;
                    props.number.maximum = 255.0;
                    props.number.decimals = 0;
                } else {
                    props.number.speed = COLOUR_CHANNEL_SPEED;
                    props.number.rounded = true;
                    if (!model.hdr) {
                        props.number.minimum = 0.0;
                        props.number.maximum = 1.0;
                    }
                }
                const edit_result edited = vector_field(
                  CHANNELS_KEY,
                  std::span<f32>(channels.data(), count),
                  props,
                  parts.channels
                );
                if (edited.changed || edited.committed || edited.cancelled) {
                    for (usize index = 0; index < count; ++index) {
                        model.value[index] = model.bytes ? std::round(std::clamp(channels[index], 0.0f, 255.0f)) :
                          channels[index];
                    }
                }
                detail::join_results(result, edited);
            }

            // A field may have changed the colour: the hue, saturation and value follow it from the next frame.
            sync(state, model);
            write_picker_state(state);
            return result;
        }
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Colour model

    hsv_colour to_hsv(f32 r, f32 g, f32 b) noexcept {
        const f32 red = unit(r);
        const f32 green = unit(g);
        const f32 blue = unit(b);
        const f32 high = std::max({red, green, blue});
        const f32 low = std::min({red, green, blue});
        const f32 range = high - low;
        hsv_colour hsv = {};
        hsv.v = high;
        hsv.s = high > 0.0f ? range / high : 0.0f;
        if (range <= 0.0f) {
            return hsv;
        }
        f32 sixths = 0.0f;
        if (high == red) {
            sixths = (green - blue) / range;
            if (sixths < 0.0f) {
                sixths += 6.0f;
            }
        } else if (high == green) {
            sixths = (blue - red) / range + 2.0f;
        } else {
            sixths = (red - green) / range + 4.0f;
        }
        hsv.h = sixths / 6.0f;
        if (hsv.h >= 1.0f) {
            hsv.h -= 1.0f;
        }
        return hsv;
    }

    math::vec3 to_rgb(const hsv_colour &hsv) noexcept {
        const f32 hue = unit(hsv.h);
        const f32 saturation = unit(hsv.s);
        const f32 value = unit(hsv.v);
        const f32 sixths = (hue >= 1.0f ? 0.0f : hue) * 6.0f;
        const f32 sector = std::floor(sixths);
        const f32 fraction = sixths - sector;
        const f32 p = value * (1.0f - saturation);
        const f32 q = value * (1.0f - saturation * fraction);
        const f32 t = value * (1.0f - saturation * (1.0f - fraction));
        switch (static_cast<i32>(sector)) {
            case 0:
                return math::vec3(value, t, p);
            case 1:
                return math::vec3(q, value, p);
            case 2:
                return math::vec3(p, value, t);
            case 3:
                return math::vec3(p, q, value);
            case 4:
                return math::vec3(t, p, value);
            default:
                return math::vec3(value, p, q);
        }
    }

    std::string_view detail::hex_text(
      const theme_colour &colour,
      std::array<char, detail::HEX_TEXT_SIZE> &buffer
    ) noexcept {
        constexpr std::string_view DIGITS = "0123456789abcdef";
        const std::array<u8, 4> channels = {colour.r, colour.g, colour.b, colour.a};
        const usize count = colour.a == 255 ? 3 : 4;
        buffer[0] = '#';
        for (usize index = 0; index < count; ++index) {
            buffer[1 + index * 2] = DIGITS[channels[index] >> 4u];
            buffer[2 + index * 2] = DIGITS[channels[index] & 0x0Fu];
        }
        return std::string_view(buffer.data(), 1 + count * 2);
    }

    void paint_checkerboard(const painter &paint, const rect &area, f32 radius, corner_flags corners) {
        if (paint.draw_list() == nullptr || area.empty()) {
            return;
        }
        const token_set &tokens = paint.tokens();
        const f32 size = std::max(1.0f, px(CHECKER_SIZE, tokens));
        // Snapped, as the painter snaps the colour drawn over it.
        const rect shape = snap(area);
        const clip_scope clip(paint, shape);
        paint.fill_colour(shape, CHECKER_LIGHT, radius, corners);
        const f32 columns = std::ceil(shape.width() / size);
        const f32 rows = std::ceil(shape.height() / size);
        // Bounded by the area's size; a strip or chip holds a few dozen squares.
        constexpr f32 MOST_SQUARES = 4096.0f;
        if (columns * rows > MOST_SQUARES) {
            return;
        }
        // The outline a colour rounded the same fills (ImGui's own path for it, point for point), to which the squares
        // in a rounded corner are cut, so no grey shows past a rounded edge; a square elsewhere is a plain fill.
        ImDrawList &list = *paint.draw_list();
        outline_points outline = {};
        usize outlineCount = 0;
        if (radius > 0.0f && corners != corner_flags::NONE) {
            list.PathRect(to_im(shape.min), to_im(shape.max), radius, draw_flags_of(corners));
            if (list._Path.Size >= 3 && static_cast<usize>(list._Path.Size) <= outline.size()) {
                outlineCount = static_cast<usize>(list._Path.Size);
                std::copy_n(list._Path.Data, outlineCount, outline.begin());
            }
            list.PathClear();
        }
        const ImU32 dark = IM_COL32(CHECKER_DARK.r, CHECKER_DARK.g, CHECKER_DARK.b, CHECKER_DARK.a);
        for (f32 row = 0.0f; row < rows; row += 1.0f) {
            for (f32 column = std::fmod(row, 2.0f); column < columns; column += 2.0f) {
                const math::vec2 corner(shape.min.x + column * size, shape.min.y + row * size);
                const math::vec2 far(std::min(corner.x + size, shape.max.x), std::min(corner.y + size, shape.max.y));
                const rect square{corner, far};
                if (outlineCount == 0 || !in_rounded_corner(square, shape, radius, corners)) {
                    paint.fill_colour(square, CHECKER_DARK);
                    continue;
                }
                outline_points cut = {};
                cut[0] = to_im(square.min);
                cut[1] = ImVec2(square.max.x, square.min.y);
                cut[2] = to_im(square.max);
                cut[3] = ImVec2(square.min.x, square.max.y);
                const usize count = clip_to_outline(outline, outlineCount, to_im(shape.centre()), cut, 4);
                if (count < 3) {
                    continue;
                }
                // Hard edges, as the plain squares beside it have (an anti-aliased fill would soften its inner ones).
                const ImDrawListFlags flags = list.Flags;
                list.Flags &= ~ImDrawListFlags_AntiAliasedFill;
                list.AddConvexPolyFilled(cut.data(), static_cast<int>(count), dark);
                list.Flags = flags;
            }
        }
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Colour picker

    colour_picker_parts arrange_colour_picker(
      const math::vec2 &origin,
      bool alpha,
      bool before,
      bool hex,
      const token_set &tokens
    ) noexcept {
        colour_picker_parts parts = {};
        const f32 gap = tokens.px(metric::GAP_ROW);
        const f32 channel = px(COLOUR_CHANNEL_WIDTH, tokens);
        // Four channels as a vector field lays them out, so each channel's field is a vector component's.
        const f32 width = channel * 4.0f + tokens.px(metric::GAP_VECTOR) * 3.0f;
        const f32 row = tokens.px(metric::CONTROL_TINY);
        const f32 strip = px(PICKER_STRIP_HEIGHT, tokens);
        f32 y = origin.y;
        const auto take = [&](f32 height) {
            const rect area = rect::at(math::vec2(origin.x, y), math::vec2(width, height));
            y += height + gap;
            return area;
        };
        parts.area = take(px(PICKER_AREA_HEIGHT, tokens));
        parts.hue = take(strip);
        if (alpha) {
            parts.alpha = take(strip);
        }
        const rect chips = take(row);
        const f32 chip = px(PICKER_CHIP_WIDTH, tokens);
        f32 x = origin.x;
        if (before) {
            parts.before = rect::at(math::vec2(x, chips.min.y), math::vec2(chip, row));
            x += chip;
        }
        parts.now = rect::at(math::vec2(x, chips.min.y), math::vec2(chip, row));
        x += chip + gap;
        const rect rest{math::vec2(x, chips.min.y), math::vec2(std::max(x, chips.max.x), chips.max.y)};
        if (hex) {
            parts.hex = rest;
        } else {
            parts.intensity = rest;
        }
        parts.channels = rect::at(math::vec2(origin.x, y), math::vec2(width, row));
        y += row;
        parts.size = math::vec2(width, y - origin.y);
        return parts;
    }

    f32 hdr_intensity(std::span<const f32> channels) noexcept {
        f32 largest = 1.0f;
        for (usize index = 0; index < std::min<usize>(channels.size(), 3); ++index) {
            if (std::isfinite(channels[index])) {
                largest = std::max(largest, channels[index]);
            }
        }
        return largest;
    }

    std::string_view intensity_text(f32 now, std::optional<f32> before, std::span<char> buffer) noexcept {
        // A number to at most two decimals, its trailing zeros (and a lone point) left out: "1", "2.4", "2.45"; ""
        // when it does not fit 'into'.
        constexpr usize NUMBER_CHARS = 64;
        const auto number = [](f32 value, std::span<char, NUMBER_CHARS> into) noexcept {
            char *const at = into.data();
            char *const end = at + into.size();
            const std::to_chars_result written = std::to_chars(at, end, value, std::chars_format::fixed, 2);
            if (written.ec != std::errc()) {
                return std::string_view();
            }
            char *last = written.ptr;
            if (std::find(at, last, '.') != last) {
                while (last > at && *(last - 1) == '0') {
                    --last;
                }
                if (last > at && *(last - 1) == '.') {
                    --last;
                }
            }
            return std::string_view(at, static_cast<usize>(last - at));
        };
        std::array<char, NUMBER_CHARS> beforeText = {};
        std::array<char, NUMBER_CHARS> nowText = {};
        const std::string_view nowShown = number(now, nowText);
        const std::string_view beforeShown = before.has_value() ? number(*before, beforeText) : std::string_view();
        // Changed as it reads: an edit below the shown precision (2.4 to 2.403) leaves one number, not "2.4 -> 2.4".
        const bool changed = before.has_value() && beforeShown != nowShown;
        // The parts, each written whole or not at all, so the text never ends inside a character or a number; the
        // parts after one that does not fit are left out. The arrow goes with the number after it.
        constexpr std::string_view ARROW = " \xE2\x86\x92 ";
        const std::array<std::string_view, 4> parts = {
            "Intensity ",
            changed ? beforeShown : std::string_view(),
            changed ? ARROW : std::string_view(),
            nowShown,
        };
        usize length = 0;
        for (usize index = 0; index < parts.size(); ++index) {
            // The arrow and the number after it as one.
            const usize size = parts[index].size() + (index == 2 ? parts[3].size() : 0);
            if (size > buffer.size() - length) {
                break;
            }
            std::copy_n(parts[index].data(), parts[index].size(), buffer.data() + length);
            length += parts[index].size();
        }
        return std::string_view(buffer.data(), length);
    }

    math::vec2 measure(const colour_picker_props &props, bool floats, const token_set &tokens) noexcept {
        const bool hex = !floats || !props.hdr;
        return arrange_colour_picker(math::vec2(0.0f, 0.0f), props.alpha, props.before.has_value(), hex, tokens).size;
    }

    namespace {
        /// <summary>
        /// Runs a picker over a model in its frame at 'bounds' (its top left) or at the layout cursor.
        /// </summary>
        [[nodiscard]] edit_result picker_of(
          std::string_view key,
          picker_model &model,
          const colour_picker_props &props,
          const std::optional<rect> &bounds
        ) {
            kit_context &kit = require_kit();
            const token_set &tokens = kit.tokens();
            const bool hex = model.bytes || !model.hdr;
            const math::vec2 size = measure(props, !model.bytes, tokens);
            std::optional<rect> area = std::nullopt;
            if (bounds.has_value()) {
                area = rect::at(bounds->min, size);
            }
            const widget_options options = detail::frame_options(widget_kind::COLOUR_PICKER);
            return detail::with_scope(key, area, size, options, [&](widget_scope &frame) {
                const layout_guard layout;
                frame.describe(colour_token::CLEAR, colour_token::CLEAR, colour_token::STRONG, type_role::MONO);
                const colour_picker_parts parts = arrange_colour_picker(
                  frame.bounds().min,
                  model.alpha,
                  props.before.has_value(),
                  hex,
                  tokens
                );
                const id_scope ids(key);
                return run_picker(frame, parts, model, props.before);
            });
        }
    }

    edit_result colour_picker(
      std::string_view key,
      theme_colour &value,
      const colour_picker_props &props,
      const std::optional<rect> &bounds
    ) {
        picker_model model = {};
        model.value = {
          static_cast<f32>(value.r),
          static_cast<f32>(value.g),
          static_cast<f32>(value.b),
          static_cast<f32>(value.a),
        };
        model.channels = 4;
        model.bytes = true;
        model.alpha = props.alpha;
        const edit_result result = picker_of(key, model, props, bounds);
        const auto byte = [](f32 channel) noexcept {
            return static_cast<u8>(std::lround(std::clamp(channel, 0.0f, 255.0f)));
        };
        const theme_colour edited{
          byte(model.value[0]),
          byte(model.value[1]),
          byte(model.value[2]),
          props.alpha ? byte(model.value[3]) : value.a,
        };
        if (edited != value) {
            value = edited;
        }
        return result;
    }

    edit_result colour_picker(
      std::string_view key,
      std::span<f32> channels,
      const colour_picker_props &props,
      const std::optional<rect> &bounds
    ) {
        CONJURE_ASSERT(channels.size() == 3 || channels.size() == 4, "a colour picker has 3 or 4 float channels");
        if (channels.size() != 3 && channels.size() != 4) {
            return {};
        }
        picker_model model = {};
        model.value = {channels[0], channels[1], channels[2], channels.size() == 4 ? channels[3] : 1.0f};
        model.channels = channels.size();
        model.bytes = false;
        model.hdr = props.hdr;
        model.alpha = props.alpha && channels.size() == 4;
        const edit_result result = picker_of(key, model, props, bounds);
        for (usize index = 0; index < channels.size(); ++index) {
            if (channels[index] != model.value[index]) {
                channels[index] = model.value[index];
            }
        }
        return result;
    }
}
