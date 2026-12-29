#include "conjure/testing/doctest.h"

#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/assert_capture.h"

#include "kit/support/kit_test_support.h"
#include "kit/text/bundled_font_support.h"

#include "editor/kit/typography.h"

#include "conjure/core/math.h"
#include "conjure/core/types.h"
#include "conjure/editor/kit/controls.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/paint.h"
#include "conjure/editor/kit/record.h"
#include "conjure/editor/kit/tokens.h"
#include "conjure/editor/kit/widget.h"
#include "conjure/editor/theme.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <functional>
#include <limits>
#include <map>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

// controls.h (docs/design/04b_editor_widget_kit.md 3.16.4): the sizes of the mockup (3.16.3), the tokens of every
// derived state (3.16.2), behaviour through the mouse, keyboard activation and the disabled stack, the frame record,
// and no stock ImGui: zero canary vertices and zero stock items.

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::kit;

namespace {
    constexpr f32 CELL = 12.0f * 0.6f;              // one character of a 12 px role in fixed_text_metrics

    [[nodiscard]] theme_colour colour_of(kit_test::kit_test_frame &frame, colour_token token) {
        return frame.kit().tokens().colour(token);
    }

    [[nodiscard]] const record_item &recorded(kit_test::kit_test_frame &frame, std::string_view key) {
        const record_item *item = frame.kit().record().find(key);
        REQUIRE(item != nullptr);
        return *item;
    }

    /// <summary>
    /// A record item's drawing tokens as one value.
    /// </summary>
    [[nodiscard]] tone_colours tokens_of(const record_item &item) noexcept {
        return tone_colours{item.fill, item.line, item.text};
    }

    /// <summary>
    /// Hovers, presses and releases the mouse at 'point' over four frames of 'draw' (the first frame lets ImGui know
    /// the window, so the hover counts).
    /// </summary>
    void click(kit_test::kit_test_frame &frame, const math::vec2 &point, const std::function<void()> &draw) {
        frame.set_mouse(point, false);
        draw();
        draw();
        frame.set_mouse(point, true);
        draw();
        frame.set_mouse(point, false);
        draw();
    }

    /// <summary>
    /// One frame of a body drawn in a previewed state (NONE: as it is).
    /// </summary>
    ImGuiWindow *frame_in(kit_test::kit_test_frame &frame, item_state_flags look, const std::function<void()> &body) {
        return frame.frame([&] {
            const state_preview_scope preview(look);
            body();
        });
    }

    constexpr item_state_flags HOVERED = item_state_flags::HOVERED;
    constexpr item_state_flags HELD = item_state_flags::HOVERED | item_state_flags::HELD;

    /// <summary>
    /// How a control is drawn under the pointer in a pointer test: as it is, disabled, after an item drawn earlier
    /// asked for a resize, or under a window drawn after it over the pointer.
    /// </summary>
    enum class pointer_setting : u8 {
        PLAIN,
        DISABLED,
        RESIZING,
        COVERED
    };

    /// <summary>
    /// The pointer ImGui is asked for after two frames of 'body' with the mouse at 'at' in 'setting' (ImGui chooses
    /// the hovered window from the frame before).
    /// </summary>
    [[nodiscard]] ImGuiMouseCursor pointer_over(
      kit_test::kit_test_frame &frame,
      const math::vec2 &at,
      pointer_setting setting,
      const std::function<void()> &body
    ) {
        frame.set_mouse(at, false);
        for (int pass = 0; pass < 2; ++pass) {
            (void) frame.frame([&] {
                if (setting == pointer_setting::RESIZING) {
                    ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
                }
                {
                    const disabled_scope off(setting == pointer_setting::DISABLED);
                    body();
                }
                if (setting == pointer_setting::COVERED) {
                    ImGui::SetNextWindowPos(ImVec2(at.x - 40.0f, at.y - 40.0f));
                    ImGui::SetNextWindowSize(ImVec2(80.0f, 80.0f));
                    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings;
                    (void) ImGui::Begin("Cover", nullptr, flags);
                    ImGui::End();
                }
            });
        }
        return ImGui::GetMouseCursor();
    }

    // The six original built-ins, in order: the tables of per-theme figures below are theirs.
    constexpr std::array<std::string_view, 6> BUILT_INS = {
        "Midnight", "Autumn", "Deep Ocean", "Aurora", "Synthwave", "High contrast",
    };

    [[nodiscard]] ImU32 packed(const theme_colour &colour) noexcept {
        return IM_COL32(colour.r, colour.g, colour.b, colour.a);
    }

    [[nodiscard]] theme_colour unpacked(ImU32 colour) noexcept {
        return theme_colour{
          static_cast<u8>((colour >> IM_COL32_R_SHIFT) & 0xFFu),
          static_cast<u8>((colour >> IM_COL32_G_SHIFT) & 0xFFu),
          static_cast<u8>((colour >> IM_COL32_B_SHIFT) & 0xFFu),
          static_cast<u8>((colour >> IM_COL32_A_SHIFT) & 0xFFu),
        };
    }

    /// <summary>
    /// The opaque colours of the vertices inside 'area' (its edges included), each with its vertex count: what a widget
    /// drew there. Anti-aliasing's fringe is transparent and left out.
    /// </summary>
    [[nodiscard]] std::map<ImU32, usize> opaque_colours_inside(const ImDrawList &drawList, const rect &area) {
        std::map<ImU32, usize> colours = {};
        for (const ImDrawVert &vertex : drawList.VtxBuffer) {
            const bool insideX = vertex.pos.x >= area.min.x && vertex.pos.x <= area.max.x;
            const bool insideY = vertex.pos.y >= area.min.y && vertex.pos.y <= area.max.y;
            if (insideX && insideY && ((vertex.col >> IM_COL32_A_SHIFT) & 0xFFu) == 0xFFu) {
                ++colours[vertex.col];
            }
        }
        return colours;
    }

    /// <summary>
    /// How many of the counted vertices have 'colour'.
    /// </summary>
    [[nodiscard]] usize vertices_of(const std::map<ImU32, usize> &colours, const theme_colour &colour) {
        const auto found = colours.find(packed(colour));
        return found == colours.end() ? 0 : found->second;
    }

    /// <summary>
    /// The contrast a disabled widget's content keeps on a surface: the class faint is in there (4.5:1 where faint
    /// reaches it, else 3:1), or faint's own below both.
    /// </summary>
    [[nodiscard]] f64 faint_class_floor(const theme_colour &faint, const theme_colour &surface) {
        const f64 contrast = theme_contrast_ratio(faint, surface);
        if (contrast >= MIN_TEXT_CONTRAST) {
            return MIN_TEXT_CONTRAST;
        }
        return contrast >= MIN_FAINT_CONTRAST ? MIN_FAINT_CONTRAST : contrast;
    }

    /// <summary>
    /// The glyph a cut text ends with in a font: the ellipsis character, or the full stop of the three dots the
    /// typography draws when the font has none.
    /// </summary>
    [[nodiscard]] const ImFontGlyph *ellipsis_glyph(ImFont *font) {
        REQUIRE(font != nullptr);
        const ImFontGlyph *glyph = font->FindGlyphNoFallback(static_cast<ImWchar>(0x2026));
        return glyph != nullptr ? glyph : font->FindGlyphNoFallback(static_cast<ImWchar>('.'));
    }

    /// <summary>
    /// The quads of a glyph in a draw list: each has one vertex at the glyph's top-left corner of the atlas.
    /// </summary>
    [[nodiscard]] usize glyph_quads(const ImDrawList &drawList, const ImFontGlyph &glyph) {
        usize count = 0;
        for (const ImDrawVert &vertex : drawList.VtxBuffer) {
            if (vertex.uv.x == glyph.U0 && vertex.uv.y == glyph.V0) {
                ++count;
            }
        }
        return count;
    }
}

TEST_SUITE("editor/kit/controls") {
    TEST_CASE("height_of and size_of - the mockup's control sizes, scaled with the kit") {
        const token_set tokens = make_token_set(kit_test::builtin("Midnight"));
        CHECK(height_of(control_height::REGULAR, tokens) == 26.0f);
        CHECK(height_of(control_height::SMALL, tokens) == 24.0f);
        CHECK(height_of(control_height::TINY, tokens) == 22.0f);
        CHECK(height_of(control_height::LARGE, tokens) == 28.0f);
        CHECK(size_of(icon_button_size::REGULAR, tokens) == math::vec2(28.0f, 26.0f));
        CHECK(size_of(icon_button_size::PLAY, tokens) == math::vec2(34.0f, 26.0f));
        CHECK(size_of(icon_button_size::HEADER, tokens) == math::vec2(22.0f, 22.0f));
        const token_set large = make_token_set(kit_test::builtin("Midnight"), 1.5f);
        CHECK(height_of(control_height::REGULAR, large) == 39.0f);
        CHECK(size_of(icon_button_size::REGULAR, large) == math::vec2(42.0f, 39.0f));
    }

    TEST_CASE("button - measures padding, icon, label, detail, shortcut and chevron with GAP_ROW between them") {
        const fixed_text_metrics metrics;
        const token_set tokens = make_token_set(kit_test::builtin("Midnight"));
        const math::vec2 pivot = measure(button_props{.label = "Pivot", .detail = "Local"}, metrics, tokens);
        CHECK(pivot.x == doctest::Approx(10.0f + 5.0f * CELL + 6.0f + 5.0f * CELL + 10.0f));
        CHECK(pivot.y == 26.0f);
        const button_props snap = {.label = "Snap", .icon = "snap.grid", .detail = "0.5", .monoDetail = true};
        CHECK(measure(snap, metrics, tokens).x == doctest::Approx(10.0f + 14.0f + 6.0f + 4.0f * CELL + 6.0f +
          3.0f * CELL + 10.0f));
        const button_props layout = {.label = "Layout", .detail = "Default", .dropdown = true};
        CHECK(measure(layout, metrics, tokens).x == doctest::Approx(10.0f + 6.0f * CELL + 6.0f + 7.0f * CELL + 6.0f +
          10.0f + 10.0f));
        const button_props focus = {.label = "Focus", .shortcut = "F", .height = control_height::SMALL};
        const math::vec2 focusSize = measure(focus, metrics, tokens);
        CHECK(focusSize.x == doctest::Approx(10.0f + 5.0f * CELL + 6.0f + CELL + 10.0f));
        CHECK(focusSize.y == 24.0f);
        // The inspector's Entity button: padding 8, a 13 px pin.
        const button_props entity = {
          .label = "Entity",
          .icon = "persist.pin.outline",
          .iconSize = metric::PIN_ICON,
          .compact = true,
        };
        CHECK(measure(entity, metrics, tokens).x == doctest::Approx(8.0f + 13.0f + 6.0f + 6.0f * CELL + 8.0f));
        // Nothing but the padding, and the other heights.
        CHECK(measure(button_props{}, metrics, tokens) == math::vec2(20.0f, 26.0f));
        CHECK(measure(button_props{.height = control_height::LARGE}, metrics, tokens).y == 28.0f);
        CHECK(measure(button_props{.height = control_height::TINY}, metrics, tokens).y == 22.0f);
    }

    TEST_CASE("button - the value button at rest, hovered and held, pressed on release") {
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        const button_props props = {.label = "Pivot", .detail = "Local"};
        const rect bounds = rect::at(math::vec2(20.0f, 20.0f), math::vec2(98.0f, 26.0f));
        bool pressed = false;
        const ImGuiWindow *window = nullptr;
        const std::function<void()> draw = [&] {
            window = frame.frame([&] {
                pressed = button("pivot", props, bounds) || pressed;
            });
        };
        frame.set_mouse(math::vec2(400.0f, 400.0f), false);
        draw();
        const record_item &rest = recorded(frame, "pivot");
        CHECK(rest.kind == widget_kind::BUTTON);
        CHECK(rest.bounds == bounds);
        CHECK(tokens_of(rest) == tone_colours{colour_token::CONTROL, colour_token::CONTROL_LINE,
          colour_token::BODY_TEXT});
        CHECK(rest.role == type_role::CONTROL);
        CHECK(frame.kit().record().text_of(rest) == "Pivot Local");
        // The fill covers the button, the edge lies inside it: its anti-aliased fringe reaches a pixel out, a hair
        // beyond with ImGui's approximate square root.
        const ImDrawList &drawList = kit_test::window_draw_list(window);
        CHECK(kit_test::near(kit_test::vertex_bounds(drawList, colour_of(frame, colour_token::CONTROL)), bounds));
        const rect edge = kit_test::vertex_bounds(drawList, colour_of(frame, colour_token::CONTROL_LINE));
        CHECK(kit_test::near(edge, bounds.inset(-1.0f), 0.01f));

        frame.set_mouse(math::vec2(40.0f, 30.0f), false);
        draw();
        draw();
        CHECK(recorded(frame, "pivot").fill == colour_token::CONTROL_HOVERED);
        CHECK(ImGui::GetMouseCursor() == ImGuiMouseCursor_Hand);
        frame.set_mouse(math::vec2(40.0f, 30.0f), true);
        draw();
        CHECK(recorded(frame, "pivot").fill == colour_token::CONTROL_HELD);
        CHECK_FALSE(pressed);
        frame.set_mouse(math::vec2(40.0f, 30.0f), false);
        draw();
        CHECK(pressed);
        CHECK(recorded(frame, "pivot").has(item_state_flags::PRESSED));
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("icon_button - hover shows a hand or a forbidden sign and preserves a resize cursor") {
        kit_test::kit_test_frame frame;
        frame.kit().set_canary_enabled(true);
        (void) frame.frame([] {});
        kit_test::kit_probe_scope probe;
        const rect bounds = rect::at(math::vec2(20.0f, 20.0f), math::vec2(28.0f, 26.0f));
        const auto draw = [&](bool disabled, bool resizing) {
            (void) frame.frame([&] {
                const stock_canary_scope canary;
                const disabled_scope off(disabled);
                if (resizing) {
                    ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
                }
                CHECK_FALSE(icon_button("select", {.icon = "tool.select", .label = "Select"}, bounds));
            });
            CHECK(frame.last_canary().vertices == 0);
            CHECK(probe.stock_items() == 0);
        };
        frame.set_mouse(bounds.centre(), false);
        draw(false, false);
        CHECK(ImGui::GetMouseCursor() == ImGuiMouseCursor_Hand);
        draw(true, false);
        CHECK(ImGui::GetMouseCursor() == ImGuiMouseCursor_NotAllowed);
        CHECK_FALSE(recorded(frame, "select").has(item_state_flags::HOVERED));
        draw(false, true);
        CHECK(ImGui::GetMouseCursor() == ImGuiMouseCursor_ResizeEW);
    }

    TEST_CASE("button - tones and looks take their tokens in every state") {
        kit_test::kit_test_frame frame;
        struct expected_look {
            button_props props = {};
            tone_colours rest = {};
            colour_token hovered = colour_token::CLEAR;
            colour_token held = colour_token::CLEAR;
        };
        const std::array<expected_look, 8> looks = {{
            {
              {.label = "Persist 4", .icon = "persist.pin", .emphasis = tone::PERSIST},
              {colour_token::PERSIST_SOFT, colour_token::PERSIST, colour_token::PERSIST},
              colour_token::PERSIST_HOVERED,
              colour_token::PERSIST_HELD,
            },
            {
              {.label = "Playing", .emphasis = tone::PLAY},
              {colour_token::PLAY_SOFT, colour_token::PLAY, colour_token::PLAY_TEXT},
              colour_token::PLAY_HOVERED,
              colour_token::PLAY_HELD,
            },
            {
              {.label = "On", .emphasis = tone::ACCENT},
              {colour_token::ACCENT_SOFT, colour_token::ACCENT, colour_token::ACCENT_TEXT},
              colour_token::SELECTED_HOVERED,
              colour_token::SELECTED_HELD,
            },
            {
              {.label = "File", .look = button_look::GHOST},
              {colour_token::CLEAR, colour_token::CLEAR, colour_token::BODY_TEXT},
              colour_token::GHOST_HOVERED,
              colour_token::GHOST_HELD,
            },
            {
              {.label = "Apply", .look = button_look::PRIMARY},
              {colour_token::ACCENT_FILL, colour_token::CLEAR, colour_token::ACCENT_FILL_TEXT},
              colour_token::ACCENT_HOVERED,
              colour_token::ACCENT_HELD,
            },
            // The warning and error tones step under their own colours (3.16.12), not the ghost's. A framed error
            // button is filled at rest, a ghost one clear.
            {
              {.label = "Warn", .emphasis = tone::WARNING},
              {colour_token::CLEAR, colour_token::WARNING, colour_token::WARNING},
              colour_token::ALERT_HOVERED,
              colour_token::ALERT_HELD,
            },
            {
              {.label = "Delete", .look = button_look::GHOST, .emphasis = tone::ERR},
              {colour_token::CLEAR, colour_token::CLEAR, colour_token::ERR},
              colour_token::ALERT_HOVERED,
              colour_token::ALERT_HELD,
            },
            {
              {.label = "Remove", .emphasis = tone::ERR},
              {colour_token::ERROR_SOFT, colour_token::ERR, colour_token::ERR},
              colour_token::ERROR_HOVERED,
              colour_token::ERROR_HELD,
            },
        }};
        for (const expected_look &look : looks) {
            CAPTURE(look.props.label);
            (void) frame_in(frame, item_state_flags::NONE, [&] {
                (void) button("sample", look.props);
            });
            CHECK(tokens_of(recorded(frame, "sample")) == look.rest);
            (void) frame_in(frame, HOVERED, [&] {
                (void) button("sample", look.props);
            });
            CHECK(recorded(frame, "sample").fill == look.hovered);
            (void) frame_in(frame, HELD, [&] {
                (void) button("sample", look.props);
            });
            CHECK(recorded(frame, "sample").fill == look.held);
            // The preview changes the look, never the state.
            CHECK_FALSE(recorded(frame, "sample").has(item_state_flags::HOVERED));
        }
    }

    TEST_CASE("button - DASHED draws its edge as dashes with solid corner arcs (Add component)") {
        kit_test::kit_test_frame frame;
        const theme_colour line = colour_of(frame, colour_token::CONTROL_LINE);
        const rect bounds = rect::at(math::vec2(10.0f, 10.0f), math::vec2(300.0f, 28.0f));
        const ImGuiWindow *framed = frame.frame([&] {
            (void) button("framed", {.label = "Add component", .height = control_height::LARGE}, bounds);
        });
        const usize solid = kit_test::count_vertices(kit_test::window_draw_list(framed), line);
        const ImGuiWindow *dashed = frame.frame([&] {
            const button_props add = {
              .label = "Add component",
              .icon = "action.add",
              .look = button_look::DASHED,
              .height = control_height::LARGE,
              .iconSize = metric::ICON_SMALL,
              .fill = true,
            };
            (void) button("dashed", add, bounds);
        });
        const ImDrawList &drawList = kit_test::window_draw_list(dashed);
        // 3 px dashes with 3 px gaps along a 300 x 28 edge: far more vertices than one outline.
        CHECK(kit_test::count_vertices(drawList, line) > solid * 4);
        const rect edge = kit_test::vertex_bounds(drawList, line);
        CHECK(edge.min.x >= bounds.min.x - 1.0f);
        CHECK(edge.max.y <= bounds.max.y + 1.0f);
        // Unfilled at rest, as the mockup's Add component (3.16.12).
        CHECK(recorded(frame, "dashed").fill == colour_token::CLEAR);
    }

    TEST_CASE("button - disabled: the rest fill, the dimmed edge and content, no hover, no press, and no preview") {
        kit_test::kit_test_frame frame;
        bool pressed = false;
        const rect bounds = rect::at(math::vec2(20.0f, 20.0f), math::vec2(80.0f, 26.0f));
        click(frame, math::vec2(30.0f, 30.0f), [&] {
            (void) frame.frame([&] {
                const disabled_scope disabled(true);
                const state_preview_scope preview(item_state_flags::HOVERED);
                pressed = button("off", {.label = "Revert", .detail = "2"}, bounds) || pressed;
            });
        });
        CHECK_FALSE(pressed);
        const record_item &item = recorded(frame, "off");
        CHECK(ImGui::GetMouseCursor() == ImGuiMouseCursor_NotAllowed);
        CHECK(item.has(item_state_flags::DISABLED));
        CHECK_FALSE(item.has(item_state_flags::HOVERED));
        const tone_colours plain = {colour_token::CONTROL, colour_token::DISABLED_LINE, colour_token::DISABLED_TEXT};
        CHECK(tokens_of(item) == plain);

        // Every tone and look takes the one disabled look; a toggle or pin that is on keeps a plain fill and the
        // dimmed edge, which shows it is on where the control fill is the colour around it (High contrast).
        (void) frame.frame([] {
            const disabled_scope disabled(true);
            (void) button("primary", {.label = "Apply", .look = button_look::PRIMARY});
            (void) button("persist", {.label = "Persist 4", .emphasis = tone::PERSIST});
            (void) button("ghost", {.label = "File", .look = button_look::GHOST});
            (void) button("dashed", {.label = "Add component", .look = button_look::DASHED});
            (void) toggle("on", {.icon = "tool.move", .on = true});
            (void) toggle("off", {.icon = "tool.move"});
            (void) pin_toggle("pin", {.on = true});
            (void) pin_toggle("unpinned", {});
            (void) icon_button("icon", {.icon = "tool.select", .iconColour = colour_token::FAINT});
            label({.text = "hint", .colour = colour_token::FAINT});
        });
        CHECK(tokens_of(recorded(frame, "primary")) == plain);
        CHECK(tokens_of(recorded(frame, "persist")) == plain);
        // A dashed outline stays unfilled, its dashes dimmed.
        CHECK(tokens_of(recorded(frame, "dashed")) == tone_colours{colour_token::CLEAR, colour_token::DISABLED_LINE,
          colour_token::DISABLED_TEXT});
        CHECK(tokens_of(recorded(frame, "ghost")) == tone_colours{colour_token::CLEAR, colour_token::CLEAR,
          colour_token::DISABLED_TEXT});
        CHECK(tokens_of(recorded(frame, "on")) == plain);
        CHECK(tokens_of(recorded(frame, "off")) == tone_colours{colour_token::CLEAR, colour_token::CLEAR,
          colour_token::DISABLED_TEXT});
        CHECK(tokens_of(recorded(frame, "pin")) == tone_colours{colour_token::CONTROL, colour_token::DISABLED_LINE,
          colour_token::DISABLED_TEXT});
        CHECK(tokens_of(recorded(frame, "unpinned")) == tone_colours{colour_token::CLEAR, colour_token::CLEAR,
          colour_token::DISABLED_TEXT});
        // Content that is faint at rest dims too.
        CHECK(recorded(frame, "icon").text == colour_token::DISABLED_TEXT);
        const std::span<const record_item> items = frame.kit().record().items();
        REQUIRE_FALSE(items.empty());
        CHECK(items.back().kind == widget_kind::LABEL);
        CHECK(items.back().text == colour_token::DISABLED_TEXT);
    }

    TEST_CASE("controls - disabled in High contrast: dimmer content and edges than at rest, the on state still shown") {
        kit_test::kit_test_frame frame;
        frame.kit().apply_theme(kit_test::builtin("High contrast"));
        const token_set &tokens = frame.kit().tokens();
        const theme_colour text = tokens.colour(colour_token::BODY_TEXT);
        const theme_colour faint = tokens.colour(colour_token::FAINT);
        const theme_colour edge = tokens.colour(colour_token::CONTROL_LINE);
        const theme_colour dimText = tokens.colour(colour_token::DISABLED_TEXT);
        const theme_colour dimEdge = tokens.colour(colour_token::DISABLED_LINE);
        REQUIRE(dimText != faint);
        REQUIRE(dimEdge != edge);
        // A framed button with an icon in the text colour, a tool that is on and a pin that is off. (The test frame
        // bakes no fonts, so the icons carry the content's colour.)
        const rect add = rect::at(math::vec2(20.0f, 20.0f), math::vec2(120.0f, 26.0f));
        const rect tool = rect::at(math::vec2(20.0f, 60.0f), math::vec2(28.0f, 26.0f));
        const rect pin = rect::at(math::vec2(60.0f, 60.0f), math::vec2(20.0f, 20.0f));
        const auto draw = [&](bool disabled) {
            return frame.frame([&] {
                const disabled_scope off(disabled);
                (void) button("add", {.label = "Add", .icon = "action.add"}, add);
                (void) toggle("tool", {.icon = "tool.move", .label = "Move (W)", .on = true}, tool);
                (void) pin_toggle("pin", {.label = "Unpinned"}, pin);
            });
        };
        const ImDrawList &rest = kit_test::window_draw_list(draw(false));
        CHECK(kit_test::count_vertices(rest, text) > 0);
        CHECK(kit_test::count_vertices(rest, edge) > 0);
        CHECK(kit_test::count_vertices(rest, faint) > 0);
        CHECK(kit_test::count_vertices(rest, dimText) == 0);
        CHECK(kit_test::count_vertices(rest, dimEdge) == 0);
        const ImDrawList &disabled = kit_test::window_draw_list(draw(true));
        // Nothing of the rest look's content, edges or faint pin is left: all of it is dimmed.
        CHECK(kit_test::count_vertices(disabled, text) == 0);
        CHECK(kit_test::count_vertices(disabled, edge) == 0);
        CHECK(kit_test::count_vertices(disabled, faint) == 0);
        CHECK(kit_test::count_vertices(disabled, dimText) > 0);
        // The dimmed edges: the button's, and the Move tool's, which is on and keeps an edge since its control fill
        // is the black around it. The pin, off, has none.
        CHECK(tokens.colour(colour_token::CONTROL) == tokens.colour(colour_token::PANEL));
        const rect edges{add.min, math::vec2(add.max.x, tool.max.y)};
        CHECK(kit_test::near(kit_test::vertex_bounds(disabled, dimEdge), edges.inset(-1.0f), 0.01f));
        CHECK(recorded(frame, "tool").line == colour_token::DISABLED_LINE);
        CHECK(recorded(frame, "pin").line == colour_token::CLEAR);
    }

    TEST_CASE("controls - High contrast's primary button, a toggle that is on and a ticked box show hover and hold") {
        kit_test::kit_test_frame frame;
        frame.kit().apply_theme(kit_test::builtin("High contrast"));
        const token_set &tokens = frame.kit().tokens();
        const rect primary = rect::at(math::vec2(20.0f, 20.0f), math::vec2(80.0f, 24.0f));
        const rect tool = rect::at(math::vec2(20.0f, 60.0f), math::vec2(28.0f, 26.0f));
        const auto draw = [&](item_state_flags look) {
            return frame_in(frame, look, [&] {
                (void) button("apply", {.label = "Apply", .look = button_look::PRIMARY}, primary);
                (void) toggle("tool", {.icon = "tool.move", .label = "Move (W)", .on = true}, tool);
                (void) checkbox("grid", {.label = "Grid", .checked = true});
            });
        };
        // Each state paints its own fill, visibly apart from the others: the yellow darkens towards the black text
        // under the pointer and pales away from it pressed (the one state rule, 3.16.12). One yellow at rest, the
        // primary button and the box step along the accent's lightness line (phase 5), the toggle by its mixes.
        const std::array<std::pair<item_state_flags, std::array<colour_token, 3>>, 3> states = {{
            {item_state_flags::NONE, {colour_token::ACCENT_FILL, colour_token::ACCENT_SOFT, colour_token::ACCENT_FILL}},
            {HOVERED, {colour_token::ACCENT_HOVERED, colour_token::SELECTED_HOVERED, colour_token::ACCENT_HOVERED}},
            {HELD, {colour_token::ACCENT_HELD, colour_token::SELECTED_HELD, colour_token::ACCENT_HELD}},
        }};
        std::array<theme_colour, 3> fills = {};
        std::array<theme_colour, 3> toggles = {};
        for (usize index = 0; index < states.size(); ++index) {
            CAPTURE(index);
            const auto &[look, expected] = states[index];
            const ImDrawList &drawList = kit_test::window_draw_list(draw(look));
            CHECK(recorded(frame, "apply").fill == expected[0]);
            CHECK(recorded(frame, "tool").fill == expected[1]);
            CHECK(recorded(frame, "grid").fill == expected[2]);
            fills[index] = tokens.colour(expected[0]);
            toggles[index] = tokens.colour(expected[1]);
            CHECK(kit_test::count_vertices(drawList, fills[index]) > 0);
            CHECK(kit_test::count_vertices(drawList, toggles[index]) > 0);
        }
        CHECK(fills[0] == toggles[0]);
        const theme_colour text = tokens.colour(colour_token::ACCENT_FILL_TEXT);
        for (const std::array<theme_colour, 3> &family : {fills, toggles}) {
            CHECK(theme_colour_difference(family[0], family[1]) >= MIN_STATE_STEP);
            CHECK(theme_colour_difference(family[1], family[2]) >= MIN_STATE_STEP);
            CHECK(theme_colour_difference(family[0], family[2]) >= MIN_HELD_STEP);
            CHECK(theme_contrast_ratio(text, family[1]) < theme_contrast_ratio(text, family[0]));
            CHECK(theme_contrast_ratio(text, family[1]) >= MIN_TEXT_CONTRAST);
            CHECK(theme_contrast_ratio(text, family[2]) > theme_contrast_ratio(text, family[0]));
        }
    }

    TEST_CASE("controls - a primary button and a tick keep accentText on an accent fill moved until it reads") {
        // 3.16.12: the theme's own ink, as on a toggle that is on, on accent moved to the lightness it reads on with
        // its hover step taken; hovered steps back towards the ink and held further from it. On the raw accent
        // Midnight's white label had 3.20:1 and Deep Ocean's pale tick 1.75:1; the dark inks that replaced them
        // (Midnight's #292929) are gone.
        constexpr std::array<std::pair<item_state_flags, colour_token>, 3> STATES = {{
            {item_state_flags::NONE, colour_token::ACCENT_FILL},
            {HOVERED, colour_token::ACCENT_HOVERED},
            {HELD, colour_token::ACCENT_HELD},
        }};
        kit_test::kit_test_frame frame;
        const std::array<std::filesystem::path, 1> folders = {editor_test::bundled_font_folder()};
        const theme &first = kit_test::builtin(BUILT_INS[0]);
        frame.kit().apply_theme(first);
        CONJURE_REQUIRE_OK(frame.kit().type().try_rebuild(first, 1.0f, folders));
        const rect primary = rect::at(math::vec2(20.0f, 20.0f), math::vec2(200.0f, 26.0f));
        const rect box = rect::at(math::vec2(20.0f, 64.0f), math::vec2(14.0f, 14.0f));
        const button_props props = {
            .label = "Apply",
            .icon = "action.add",
            .detail = "all",
            .shortcut = "F",
            .look = button_look::PRIMARY,
            .dropdown = true,
        };
        for (const std::string_view name : kit_test::builtin_theme_names()) {
            CAPTURE(name);
            const theme &value = kit_test::builtin(name);
            // The built-ins share their fonts, so the one atlas serves them all.
            REQUIRE(value.fonts == first.fonts);
            frame.kit().apply_theme(value);
            const token_set &tokens = frame.kit().tokens();
            const theme_colour ink = tokens.colour(colour_token::ACCENT_FILL_TEXT);
            const theme_colour accent = tokens.colour(colour_token::ACCENT);
            CHECK(ink == value.colours.accentText);
            std::array<f64, 3> contrasts = {};
            for (usize index = 0; index < STATES.size(); ++index) {
                const std::pair<item_state_flags, colour_token> &state = STATES[index];
                const colour_token fillToken = state.second;
                CAPTURE(to_string(fillToken));
                const ImDrawList &drawList = kit_test::window_draw_list(frame_in(frame, state.first, [&] {
                    (void) button("apply", props, primary);
                    (void) checkbox("grid", {.checked = true}, box);
                }));
                CHECK(recorded(frame, "apply").fill == fillToken);
                CHECK(recorded(frame, "apply").text == colour_token::ACCENT_FILL_TEXT);
                CHECK(recorded(frame, "grid").fill == fillToken);
                CHECK(recorded(frame, "grid").text == colour_token::ACCENT_FILL_TEXT);
                const theme_colour fill = tokens.colour(fillToken);
                CAPTURE(to_string(fill));
                // The ink reads on every state.
                contrasts[index] = theme_contrast_ratio(ink, fill);
                CHECK(contrasts[index] >= MIN_TEXT_CONTRAST);
                // Inside the button and the box only the fill and the ink are drawn: the icon, "Apply", "all", "F"
                // (nine glyphs of four vertices) and the chevron, and the tick. The raw accent fills nothing where
                // the ink does not read on it.
                const std::map<ImU32, usize> button = opaque_colours_inside(drawList, primary);
                const std::map<ImU32, usize> ticked = opaque_colours_inside(drawList, box);
                CHECK(button.size() == 2);
                CHECK(vertices_of(button, fill) > 0);
                CHECK(vertices_of(button, ink) >= 9 * 4);
                CHECK(ticked.size() == 2);
                CHECK(vertices_of(ticked, fill) > 0);
                CHECK(vertices_of(ticked, ink) > 0);
                if (theme_contrast_ratio(ink, accent) < MIN_TEXT_CONTRAST) {
                    CHECK(kit_test::count_vertices(drawList, accent) == 0);
                }
            }
            // The fill moves towards the ink under the pointer and away from it pressed.
            CHECK(contrasts[1] < contrasts[0]);
            CHECK(contrasts[2] > contrasts[0]);
        }
    }

    TEST_CASE("controls - what every family draws reads on its fill at rest, hovered and held, in every built-in") {
        // 3.16.12, the content guarantee, on the drawn vertices: inside each widget every opaque colour is its fill,
        // its edge or the content its record names (and a muted detail), and text reaches 4.5:1, an icon 3:1, on the
        // fill under it, the panel where a ghost has none. Before, High contrast's held Play icon had 2.33:1 and
        // Midnight's held detail 3.73:1. A disabled widget's content keeps the contrast class faint has on its fill.
        struct family_sample {
            std::string_view key = {};
            f64 minimum = MIN_TEXT_CONTRAST;
            colour_token detail = colour_token::CLEAR;      // a second content colour; CLEAR: none
            std::function<void()> draw = {};
        };
        const rect wide = rect::at(math::vec2(100.0f, 100.0f), math::vec2(160.0f, 26.0f));
        const rect square = rect::at(math::vec2(100.0f, 100.0f), math::vec2(34.0f, 26.0f));
        const rect pin = rect::at(math::vec2(100.0f, 100.0f), math::vec2(20.0f, 20.0f));
        const rect box = rect::at(math::vec2(100.0f, 100.0f), math::vec2(14.0f, 14.0f));
        const std::array<family_sample, 16> samples = {{
            {"framed", MIN_TEXT_CONTRAST, colour_token::MUTED, [&] {
                const button_props framed = {
                    .label = "Pivot",
                    .icon = "action.add",
                    .detail = "Local",
                    .dropdown = true,
                };
                (void) button("framed", framed, wide);
            }},
            {"ghost", MIN_TEXT_CONTRAST, colour_token::MUTED, [&] {
                (void) button("ghost", {.label = "File", .detail = "2", .look = button_look::GHOST}, wide);
            }},
            {"play", MIN_ICON_CONTRAST, colour_token::CLEAR, [&] {
                const icon_button_props play = {
                    .icon = "play.play",
                    .label = "Play (F5)",
                    .size = icon_button_size::PLAY,
                    .iconSize = metric::ICON,
                    .iconColour = colour_token::PLAY,
                };
                (void) icon_button("play", play, square);
            }},
            {"tool", MIN_ICON_CONTRAST, colour_token::CLEAR, [&] {
                (void) icon_button("tool", {.icon = "tool.move", .label = "Move (W)"}, square);
            }},
            {"unpinned", MIN_ICON_CONTRAST, colour_token::CLEAR, [&] {
                (void) pin_toggle("unpinned", {.label = "Unpinned"}, pin);
            }},
            {"primary", MIN_TEXT_CONTRAST, colour_token::CLEAR, [&] {
                const button_props primary = {
                    .label = "Apply",
                    .icon = "action.add",
                    .detail = "all",
                    .shortcut = "F",
                    .look = button_look::PRIMARY,
                    .dropdown = true,
                };
                (void) button("primary", primary, wide);
            }},
            {"ticked", MIN_ICON_CONTRAST, colour_token::CLEAR, [&] {
                (void) checkbox("ticked", {.checked = true}, box);
            }},
            {"on", MIN_TEXT_CONTRAST, colour_token::CLEAR, [&] {
                (void) toggle("on", {.icon = "tool.move", .label = "Move", .on = true, .showLabel = true}, wide);
            }},
            {"snap", MIN_TEXT_CONTRAST, colour_token::CLEAR, [&] {
                const button_props snap = {
                    .label = "Snap",
                    .detail = "0.5",
                    .emphasis = tone::ACCENT,
                    .monoDetail = true,
                };
                (void) button("snap", snap, wide);
            }},
            {"pause", MIN_TEXT_CONTRAST, colour_token::CLEAR, [&] {
                const toggle_props pause = {
                    .icon = "play.pause",
                    .label = "Pause",
                    .emphasis = tone::PLAY,
                    .on = true,
                    .showLabel = true,
                };
                (void) toggle("pause", pause, wide);
            }},
            {"playing", MIN_TEXT_CONTRAST, colour_token::CLEAR, [&] {
                (void) button("playing", {.label = "Playing", .emphasis = tone::PLAY}, wide);
            }},
            {"persist", MIN_TEXT_CONTRAST, colour_token::CLEAR, [&] {
                const button_props persist = {
                    .label = "Persist 4",
                    .icon = "persist.pin",
                    .emphasis = tone::PERSIST,
                    .iconSize = metric::PIN_ICON,
                };
                (void) button("persist", persist, wide);
            }},
            {"pinned", MIN_ICON_CONTRAST, colour_token::CLEAR, [&] {
                (void) pin_toggle("pinned", {.label = "Pinned", .on = true}, pin);
            }},
            // The warning and error tones, framed and ghost: their colour on their own steps (on the ghost's hovered
            // fill error had 4.44:1 in Midnight and 4.24:1 in High contrast).
            {"warning", MIN_TEXT_CONTRAST, colour_token::CLEAR, [&] {
                (void) button("warning", {.label = "Check", .icon = "action.add", .emphasis = tone::WARNING}, wide);
            }},
            {"error", MIN_TEXT_CONTRAST, colour_token::CLEAR, [&] {
                const button_props error = {.label = "Delete", .look = button_look::GHOST, .emphasis = tone::ERR};
                (void) button("error", error, wide);
            }},
            // A FIELD dropdown: its strong value and muted chevron on sunken, and on SUNKEN_HELD pressed.
            {"field", MIN_TEXT_CONTRAST, colour_token::MUTED, [&] {
                (void) dropdown("field", {.value = "World", .look = dropdown_look::FIELD}, wide);
            }},
        }};
        // Rest, the two previewed states, and disabled (which takes no preview).
        constexpr std::array<item_state_flags, 4> LOOKS = {
            item_state_flags::NONE, HOVERED, HELD, item_state_flags::DISABLED,
        };
        kit_test::kit_test_frame frame;
        const std::array<std::filesystem::path, 1> folders = {editor_test::bundled_font_folder()};
        const theme &first = kit_test::builtin(BUILT_INS[0]);
        frame.kit().apply_theme(first);
        CONJURE_REQUIRE_OK(frame.kit().type().try_rebuild(first, 1.0f, folders));
        for (const std::string_view name : kit_test::builtin_theme_names()) {
            CAPTURE(name);
            const theme &value = kit_test::builtin(name);
            REQUIRE(value.fonts == first.fonts);
            frame.kit().apply_theme(value);
            const token_set &tokens = frame.kit().tokens();
            const theme_colour &panel = tokens.colour(colour_token::PANEL);
            const theme_colour &faint = tokens.colour(colour_token::FAINT);
            for (const family_sample &sample : samples) {
                CAPTURE(sample.key);
                for (const item_state_flags look : LOOKS) {
                    CAPTURE(static_cast<u32>(look));
                    const bool disabled = look == item_state_flags::DISABLED;
                    const ImDrawList &drawList = kit_test::window_draw_list(frame.frame([&] {
                        const disabled_scope off(disabled);
                        const state_preview_scope preview(disabled ? item_state_flags::NONE : look);
                        sample.draw();
                    }));
                    const record_item &item = recorded(frame, sample.key);
                    CHECK(item.has(item_state_flags::DISABLED) == disabled);
                    const bool filled = item.fill != colour_token::CLEAR;
                    const theme_colour surface = filled ? tokens.colour(item.fill) : panel;
                    CAPTURE(to_string(surface));
                    std::array<colour_token, 2> contents = {item.text, colour_token::CLEAR};
                    f64 minimum = sample.minimum;
                    if (disabled) {
                        CHECK(item.text == colour_token::DISABLED_TEXT);
                        minimum = faint_class_floor(faint, surface);
                    } else {
                        contents[1] = sample.detail;
                    }

                    const std::map<ImU32, usize> drawn = opaque_colours_inside(drawList, item.bounds);
                    for (const std::pair<const ImU32, usize> &entry : drawn) {
                        const ImU32 colour = entry.first;
                        CAPTURE(to_string(unpacked(colour)));
                        const bool known = (filled && colour == packed(surface)) ||
                          (item.line != colour_token::CLEAR && colour == packed(tokens.colour(item.line))) ||
                          colour == packed(tokens.colour(contents[0])) ||
                          (contents[1] != colour_token::CLEAR && colour == packed(tokens.colour(contents[1])));
                        CHECK(known);
                    }
                    for (const colour_token content : contents) {
                        if (content == colour_token::CLEAR) {
                            continue;
                        }
                        CAPTURE(to_string(content));
                        const theme_colour &colour = tokens.colour(content);
                        CHECK(vertices_of(drawn, colour) > 0);
                        CHECK(theme_contrast_ratio(colour, surface) >= minimum);
                    }
                }
            }
        }
    }

    TEST_CASE("controls - every family moves towards its ink under the pointer and away pressed, as drawn") {
        // 3.16.12, the one state rule, on the drawn widgets of every family in every built-in: the fill under the
        // pointer lies on its ink's side of the fill at rest (the ink's contrast falls, staying at its floor) and the
        // pressed fill on the other side (the contrast rises), each visibly apart, so under the light text of the
        // dark themes every family lightens hovered and darkens pressed. A ghost's fill at rest is the panel under
        // it, as are the warning and error tones'; a clear checkbox's sunken box, and a FIELD dropdown, light their
        // edge under the pointer and step their fill pressed. High contrast's black control, panel and sunken box
        // cannot darken: pressed lies between rest and hovered there. Before, a pressed framed button, ghost or clear
        // box lightened in every theme, past or short of its hover, the primary button and the tick darkened under
        // the pointer, and a pressed FIELD dropdown kept its fill.
        struct family_widget {
            std::string_view key = {};
            colour_token ink = colour_token::BODY_TEXT;     // what the fill moves towards under the pointer
            f64 minimum = MIN_TEXT_CONTRAST;                // what the drawn content keeps; 0: the box holds none
            bool blackInContrast = false;                   // rests on High contrast's black: held goes between
            std::function<void()> draw = {};
        };
        const rect wide = rect::at(math::vec2(100.0f, 100.0f), math::vec2(160.0f, 26.0f));
        const rect square = rect::at(math::vec2(100.0f, 100.0f), math::vec2(34.0f, 26.0f));
        const rect pin = rect::at(math::vec2(100.0f, 100.0f), math::vec2(20.0f, 20.0f));
        const rect box = rect::at(math::vec2(100.0f, 100.0f), math::vec2(14.0f, 14.0f));
        const std::array<family_widget, 15> widgets = {{
            {"framed", colour_token::BODY_TEXT, MIN_TEXT_CONTRAST, true, [&] {
                (void) button("framed", {.label = "Pivot", .detail = "Local"}, wide);
            }},
            {"ghost", colour_token::BODY_TEXT, MIN_TEXT_CONTRAST, true, [&] {
                (void) button("ghost", {.label = "File", .look = button_look::GHOST}, wide);
            }},
            {"play", colour_token::PLAY, MIN_ICON_CONTRAST, true, [&] {
                const icon_button_props play = {
                    .icon = "play.play",
                    .label = "Play (F5)",
                    .size = icon_button_size::PLAY,
                    .iconSize = metric::ICON,
                    .iconColour = colour_token::PLAY,
                };
                (void) icon_button("play", play, square);
            }},
            {"unpinned", colour_token::MUTED, MIN_ICON_CONTRAST, true, [&] {
                (void) pin_toggle("unpinned", {.label = "Unpinned"}, pin);
            }},
            {"clear", colour_token::BODY_TEXT, 0.0, true, [&] {
                (void) checkbox("clear", {}, box);
            }},
            {"primary", colour_token::ACCENT_FILL_TEXT, MIN_TEXT_CONTRAST, false, [&] {
                (void) button("primary", {.label = "Apply", .look = button_look::PRIMARY}, wide);
            }},
            {"ticked", colour_token::ACCENT_FILL_TEXT, MIN_ICON_CONTRAST, false, [&] {
                (void) checkbox("ticked", {.checked = true}, box);
            }},
            {"on", colour_token::ACCENT_TEXT, MIN_TEXT_CONTRAST, false, [&] {
                (void) toggle("on", {.icon = "tool.move", .label = "Move", .on = true, .showLabel = true}, wide);
            }},
            {"snap", colour_token::ACCENT_TEXT, MIN_TEXT_CONTRAST, false, [&] {
                (void) button("snap", {.label = "Snap", .emphasis = tone::ACCENT}, wide);
            }},
            {"pause", colour_token::PLAY_TEXT, MIN_TEXT_CONTRAST, false, [&] {
                const toggle_props pause = {.label = "Pause", .emphasis = tone::PLAY, .on = true, .showLabel = true};
                (void) toggle("pause", pause, wide);
            }},
            {"persist", colour_token::PERSIST, MIN_TEXT_CONTRAST, false, [&] {
                (void) button("persist", {.label = "Persist 4", .emphasis = tone::PERSIST}, wide);
            }},
            {"pinned", colour_token::PERSIST, MIN_ICON_CONTRAST, false, [&] {
                (void) pin_toggle("pinned", {.label = "Pinned", .on = true}, pin);
            }},
            {"warning", colour_token::WARNING, MIN_TEXT_CONTRAST, true, [&] {
                (void) button("warning", {.label = "Check", .emphasis = tone::WARNING}, wide);
            }},
            {"error", colour_token::ERR, MIN_TEXT_CONTRAST, true, [&] {
                (void) button("error", {.label = "Delete", .look = button_look::GHOST, .emphasis = tone::ERR}, wide);
            }},
            {"field", colour_token::STRONG, MIN_TEXT_CONTRAST, true, [&] {
                (void) dropdown("field", {.value = "World", .look = dropdown_look::FIELD}, wide);
            }},
        }};
        constexpr std::array<item_state_flags, 3> LOOKS = {item_state_flags::NONE, HOVERED, HELD};
        kit_test::kit_test_frame frame;
        for (const std::string_view name : kit_test::builtin_theme_names()) {
            CAPTURE(name);
            frame.kit().apply_theme(kit_test::builtin(name));
            const token_set &tokens = frame.kit().tokens();
            const bool highContrast = name == "High contrast";
            const theme_colour black = {0, 0, 0, 255};
            for (const family_widget &widget : widgets) {
                CAPTURE(widget.key);
                const theme_colour &ink = tokens.colour(widget.ink);
                std::array<theme_colour, 3> fills = {};
                std::array<theme_colour, 3> edges = {};
                for (usize index = 0; index < LOOKS.size(); ++index) {
                    CAPTURE(index);
                    const ImDrawList &drawList = kit_test::window_draw_list(frame_in(frame, LOOKS[index], [&] {
                        widget.draw();
                    }));
                    const record_item &item = recorded(frame, widget.key);
                    const bool filled = item.fill != colour_token::CLEAR;
                    fills[index] = tokens.colour(filled ? item.fill : colour_token::PANEL);
                    edges[index] = tokens.colour(item.line);
                    if (filled) {
                        CHECK(vertices_of(opaque_colours_inside(drawList, item.bounds), fills[index]) > 0);
                    }
                    if (widget.minimum > 0.0) {
                        CHECK(theme_contrast_ratio(tokens.colour(item.text), fills[index]) >= widget.minimum);
                    }
                }
                CAPTURE(to_string(fills[0]));
                CAPTURE(to_string(fills[1]));
                CAPTURE(to_string(fills[2]));
                const f64 restInk = theme_contrast_ratio(ink, fills[0]);
                const f64 hoveredInk = theme_contrast_ratio(ink, fills[1]);
                const f64 heldInk = theme_contrast_ratio(ink, fills[2]);
                const bool edgeHover = widget.key == "clear" || widget.key == "field";
                if (edgeHover) {
                    // A sunken box keeps its fill under the pointer and shows the hover in its edge, faint as a field's
                    // (in High contrast faint is the darker of the two greys), so only its press follows the fills.
                    CHECK(fills[1] == fills[0]);
                    CHECK(theme_colour_difference(edges[0], edges[1]) >= MIN_STATE_STEP);
                } else {
                    CHECK(theme_colour_difference(fills[0], fills[1]) >= MIN_STATE_STEP);
                    CHECK(theme_colour_difference(fills[1], fills[2]) >= MIN_STATE_STEP);
                    CHECK(hoveredInk < restInk);
                }
                CHECK(theme_colour_difference(fills[0], fills[2]) >= MIN_STATE_STEP);
                if (highContrast && widget.blackInContrast) {
                    CHECK(heldInk < restInk);
                    if (!edgeHover) {
                        CHECK(heldInk > hoveredInk);
                    }
                    continue;
                }
                CHECK(heldInk > restInk);
                if (!highContrast) {
                    CHECK(theme_contrast_ratio(fills[2], black) < theme_contrast_ratio(fills[0], black));
                    if (!edgeHover) {
                        CHECK(theme_contrast_ratio(fills[1], black) > theme_contrast_ratio(fills[0], black));
                    }
                }
            }
        }
    }

    TEST_CASE("button - a shortcut hint is faint at rest, and hovered, held or on a tone takes its detail's colour") {
        // 3.16.12, the content guarantee: faint is held on no fill. On the plain hovered fill Midnight's faint hint had
        // 2.57:1 and High contrast's 3.64:1, under the class faint has at rest, and on High contrast's accentSoft an
        // accent-toned button's 1.33:1. Hovered or held, and on a tone, the hint takes the colour of the button's
        // detail (muted, or the tone's text), which each of those fills keeps at 4.5:1.
        struct shortcut_sample {
            std::string_view key = {};
            button_props props = {};
        };
        const rect bounds = rect::at(math::vec2(100.0f, 100.0f), math::vec2(160.0f, 26.0f));
        const std::array<shortcut_sample, 5> samples = {{
            {"framed", {.label = "Focus", .shortcut = "F"}},
            {"ghost", {.label = "Focus", .shortcut = "F", .look = button_look::GHOST}},
            {"accent", {.label = "Snap", .shortcut = "S", .emphasis = tone::ACCENT}},
            {"play", {.label = "Playing", .shortcut = "F5", .emphasis = tone::PLAY}},
            {"persist", {.label = "Persist 4", .shortcut = "P", .emphasis = tone::PERSIST}},
        }};
        constexpr std::array<item_state_flags, 3> LOOKS = {item_state_flags::NONE, HOVERED, HELD};
        kit_test::kit_test_frame frame;
        const std::array<std::filesystem::path, 1> folders = {editor_test::bundled_font_folder()};
        const theme &first = kit_test::builtin(BUILT_INS[0]);
        frame.kit().apply_theme(first);
        CONJURE_REQUIRE_OK(frame.kit().type().try_rebuild(first, 1.0f, folders));
        for (const std::string_view name : kit_test::builtin_theme_names()) {
            CAPTURE(name);
            const theme &value = kit_test::builtin(name);
            REQUIRE(value.fonts == first.fonts);
            frame.kit().apply_theme(value);
            const token_set &tokens = frame.kit().tokens();
            const theme_colour &panel = tokens.colour(colour_token::PANEL);
            const theme_colour &faint = tokens.colour(colour_token::FAINT);
            for (const shortcut_sample &sample : samples) {
                CAPTURE(sample.key);
                for (const item_state_flags look : LOOKS) {
                    CAPTURE(static_cast<u32>(look));
                    const ImDrawList &drawList = kit_test::window_draw_list(frame_in(frame, look, [&] {
                        (void) button(sample.key, sample.props, bounds);
                    }));
                    const record_item &item = recorded(frame, sample.key);
                    const bool filled = item.fill != colour_token::CLEAR;
                    const theme_colour surface = filled ? tokens.colour(item.fill) : panel;
                    CAPTURE(to_string(surface));
                    // The hint's colour: faint on the plain look at rest, else the detail's.
                    const bool plain = sample.props.emphasis == tone::NONE;
                    const bool atRest = look == item_state_flags::NONE;
                    colour_token expected = item.text;
                    if (plain) {
                        expected = atRest ? colour_token::FAINT : colour_token::MUTED;
                    }
                    const theme_colour &hint = tokens.colour(expected);
                    CAPTURE(to_string(hint));

                    // Inside the button only the fill, the edge, the label and the hint are drawn.
                    const std::map<ImU32, usize> drawn = opaque_colours_inside(drawList, item.bounds);
                    for (const std::pair<const ImU32, usize> &entry : drawn) {
                        const ImU32 colour = entry.first;
                        CAPTURE(to_string(unpacked(colour)));
                        const bool known = (filled && colour == packed(surface)) ||
                          (item.line != colour_token::CLEAR && colour == packed(tokens.colour(item.line))) ||
                          colour == packed(tokens.colour(item.text)) || colour == packed(hint);
                        CHECK(known);
                    }
                    CHECK(vertices_of(drawn, hint) >= 4);
                    if (plain && !atRest) {
                        CHECK(vertices_of(drawn, faint) == 0);
                    }
                    // A hint keeps the class faint has on the fill at rest; anywhere else 4.5:1.
                    const f64 minimum = plain && atRest ? faint_class_floor(faint, surface) : MIN_TEXT_CONTRAST;
                    CHECK(theme_contrast_ratio(hint, surface) >= minimum);
                }
            }
        }
    }

    TEST_CASE("button - keyboard activation presses it, and the focus ring hugs it from outside") {
        kit_test::kit_test_frame frame;
        const rect bounds = rect::at(math::vec2(40.0f, 40.0f), math::vec2(80.0f, 26.0f));
        bool pressed = false;
        u32 id = 0;
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                id = widget_id("keyed");
                pressed = button("keyed", {.label = "Apply"}, bounds) || pressed;
            });
        };
        draw();
        ImGui::ActivateItemByID(id);
        draw();
        draw();
        CHECK(pressed);

        // The ring: FOCUS_RING (accent), which nothing else of a framed button draws, one pixel outside the edges.
        ImGuiContext &context = *ImGui::GetCurrentContext();
        const ImGuiWindow *window = frame.frame([&] {
            context.NavId = widget_id("keyed");
            context.NavCursorVisible = true;
            (void) button("keyed", {.label = "Apply"}, bounds);
        });
        CHECK(recorded(frame, "keyed").has(item_state_flags::FOCUSED));
        CHECK(ImGui::GetMouseCursor() == ImGuiMouseCursor_Arrow);
        const rect ring = kit_test::vertex_bounds(kit_test::window_draw_list(window),
          colour_of(frame, colour_token::FOCUS_RING));
        CHECK(ring.min.x < bounds.min.x);
        CHECK(ring.max.y > bounds.max.y);
        CHECK(kit_test::near(ring, bounds.inset(-2.0f), 0.01f));
    }

    TEST_CASE("button - fill takes the line's width, an explicit rectangle is used as given, the label gives way") {
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        const rect narrow = rect::at(math::vec2(10.0f, 100.0f), math::vec2(40.0f, 24.0f));
        (void) frame.frame([&] {
            (void) button("wide", {.label = "Open", .fill = true});
            (void) button("narrow", {.label = "A label far too long", .detail = "detail"}, narrow);
        });
        const record_item &wide = recorded(frame, "wide");
        CHECK(wide.bounds.min == math::vec2(0.0f, 0.0f));
        CHECK(wide.bounds.width() == 800.0f);
        const record_item &cut = recorded(frame, "narrow");
        CHECK(cut.bounds == narrow);
        // The ellipsis shortens what is drawn; the record keeps the whole text.
        CHECK(frame.kit().record().text_of(cut) == "A label far too long detail");
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("button - corners rounds only the corners named, so a button joins the field after it") {
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        const rect joined = rect::at(math::vec2(20.0f, 20.0f), math::vec2(70.0f, 26.0f));
        const rect round = rect::at(math::vec2(20.0f, 80.0f), math::vec2(70.0f, 26.0f));
        const ImGuiWindow *window = frame.frame([&] {
            (void) button("joined", {.label = "Snap", .corners = corner_flags::LEFT}, joined);
            (void) button("round", {.label = "Snap"}, round);
        });
        // A square corner's fill has its anti-aliased inner vertex half a pixel inside the corner; a rounded one has
        // none there.
        const theme_colour control = colour_of(frame, colour_token::CONTROL);
        const auto vertex_at = [&](const math::vec2 &point) {
            for (const ImDrawVert &vertex : kit_test::window_draw_list(window).VtxBuffer) {
                const bool colour = vertex.col == IM_COL32(control.r, control.g, control.b, control.a);
                if (colour && std::abs(vertex.pos.x - point.x) < 0.01f && std::abs(vertex.pos.y - point.y) < 0.01f) {
                    return true;
                }
            }
            return false;
        };
        CHECK(vertex_at(math::vec2(joined.max.x - 0.5f, joined.min.y + 0.5f)));
        CHECK(vertex_at(math::vec2(joined.max.x - 0.5f, joined.max.y - 0.5f)));
        CHECK_FALSE(vertex_at(math::vec2(joined.min.x + 0.5f, joined.min.y + 0.5f)));
        CHECK_FALSE(vertex_at(math::vec2(round.max.x - 0.5f, round.min.y + 0.5f)));
        CHECK_FALSE(vertex_at(math::vec2(round.min.x + 0.5f, round.min.y + 0.5f)));
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("icon_button - 28 x 26 with its 16 px icon 6 in and 5 down, ghost fills, named for the record") {
        kit_test::kit_test_frame frame;
        const icon_button_props select = {.icon = "tool.select", .label = "Select (Q)"};
        const math::vec2 origin(100.0f, 100.0f);
        const ImGuiWindow *window = frame.frame([&] {
            ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y));
            (void) icon_button("select", select);
        });
        const record_item &item = recorded(frame, "select");
        CHECK(item.kind == widget_kind::ICON_BUTTON);
        CHECK(item.bounds == rect::at(origin, math::vec2(28.0f, 26.0f)));
        CHECK(frame.kit().record().text_of(item) == "Select (Q)");
        CHECK(tokens_of(item) == tone_colours{colour_token::CLEAR, colour_token::CLEAR, colour_token::BODY_TEXT});
        const rect icon = kit_test::vertex_bounds(kit_test::window_draw_list(window),
          colour_of(frame, colour_token::BODY_TEXT));
        CHECK(icon.min.x >= origin.x + 6.0f - 1.0f);
        CHECK(icon.min.y >= origin.y + 5.0f - 1.0f);
        CHECK(icon.max.x <= origin.x + 22.0f + 1.0f);
        CHECK(icon.max.y <= origin.y + 21.0f + 1.0f);
        (void) frame_in(frame, HOVERED, [&] {
            (void) icon_button("select", select);
        });
        CHECK(recorded(frame, "select").fill == colour_token::GHOST_HOVERED);
        (void) frame_in(frame, HELD, [&] {
            (void) icon_button("select", select);
        });
        CHECK(recorded(frame, "select").fill == colour_token::GHOST_HELD);

        // The play button is 34 wide with its icon in play; a header action is 22 square.
        const icon_button_props play = {
          .icon = "play.play",
          .label = "Play (F5)",
          .size = icon_button_size::PLAY,
          .iconSize = metric::ICON,
          .iconColour = colour_token::PLAY,
        };
        const ImGuiWindow *playWindow = frame.frame([&] {
            (void) icon_button("play", play);
            (void) icon_button("add", {.icon = "action.add", .size = icon_button_size::HEADER});
        });
        CHECK(recorded(frame, "play").bounds.size() == math::vec2(34.0f, 26.0f));
        CHECK(recorded(frame, "add").bounds.size() == math::vec2(22.0f, 22.0f));
        const ImDrawList &playList = kit_test::window_draw_list(playWindow);
        CHECK(kit_test::count_vertices(playList, colour_of(frame, colour_token::PLAY)) > 0);
    }

    TEST_CASE("button - an icon-only button records its name as its text, a labelled one its label") {
        const fixed_text_metrics metrics;
        const token_set tokens = make_token_set(kit_test::builtin("Midnight"));
        // The name is never drawn: an icon-only button measures its padding and its icon, with or without one.
        const button_props snap = {.icon = "snap.magnet", .name = "Snap"};
        CHECK(measure(snap, metrics, tokens) == math::vec2(10.0f + 14.0f + 10.0f, 26.0f));
        CHECK(measure(snap, metrics, tokens) == measure(button_props{.icon = "snap.magnet"}, metrics, tokens));

        kit_test::kit_test_frame frame;
        frame.kit().set_metrics(&metrics);
        const math::vec2 origin(60.0f, 60.0f);
        const ImGuiWindow *window = frame.frame([&] {
            ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y));
            (void) button("snap", snap);
        });
        const record_item &item = recorded(frame, "snap");
        CHECK(item.kind == widget_kind::BUTTON);
        CHECK(frame.kit().record().text_of(item) == "Snap");
        // The name is recorded, not painted: the content drawn is the 14 px icon alone, 10 px in.
        const rect content = kit_test::vertex_bounds(
          kit_test::window_draw_list(window),
          colour_of(frame, colour_token::BODY_TEXT)
        );
        CHECK(content.min.x >= origin.x + 10.0f - 1.0f);
        CHECK(content.max.x <= origin.x + 24.0f + 1.0f);
        (void) frame.frame([&] {
            (void) button("layout", {.label = "Layout", .name = "Not drawn"});
            (void) button("bare", {.icon = "snap.magnet"});
        });
        // A labelled button records the label it draws, as before; its name is not recorded.
        CHECK(frame.kit().record().text_of(recorded(frame, "layout")) == "Layout");
        CHECK(frame.kit().record().text_of(recorded(frame, "bare")).empty());
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("button - an icon alone stands in the middle of the rectangle given, narrow or wide") {
        kit_test::kit_test_frame frame;
        const auto drawn = [&](f32 width) {
            const rect bounds = rect::at(math::vec2(60.0f, 60.0f), math::vec2(width, 26.0f));
            const ImGuiWindow *window = frame.frame([&] {
                (void) button("next", {.icon = "snap.magnet", .name = "Next"}, bounds);
            });
            CHECK(recorded(frame, "next").bounds == bounds);
            const theme_colour ink = colour_of(frame, colour_token::BODY_TEXT);
            return kit_test::vertex_bounds(kit_test::window_draw_list(window), ink);
        };
        // At its natural width (34) the icon stands after the padding, which is the middle too.
        const rect natural = drawn(34.0f);
        REQUIRE(natural.width() > 0.0f);
        const auto moved = [&](f32 by) {
            return rect{natural.min + math::vec2(by, 0.0f), natural.max + math::vec2(by, 0.0f)};
        };
        CHECK(kit_test::near(drawn(26.0f), moved(-4.0f), 0.01f));
        CHECK(kit_test::near(drawn(80.0f), moved(23.0f), 0.01f));
    }

    TEST_CASE("icon_button - SMALL is 24 x 24 at 100 and 150 %") {
        const token_set tokens = make_token_set(kit_test::builtin("Midnight"));
        CHECK(size_of(icon_button_size::SMALL, tokens) == math::vec2(24.0f, 24.0f));
        const token_set large = make_token_set(kit_test::builtin("Midnight"), 1.5f);
        CHECK(size_of(icon_button_size::SMALL, large) == math::vec2(36.0f, 36.0f));
        const fixed_text_metrics metrics;
        CHECK(measure(icon_button_props{.size = icon_button_size::SMALL}, metrics, tokens) == math::vec2(24.0f, 24.0f));
        CHECK(measure(toggle_props{.size = icon_button_size::SMALL}, metrics, large) == math::vec2(36.0f, 36.0f));

        // The Scene view's options strip: icon buttons and toggles at the small size, their 14 px icons centred.
        kit_test::kit_test_frame frame;
        const math::vec2 origin(40.0f, 40.0f);
        const icon_button_props focus = {
          .icon = "view.focus",
          .label = "Focus (F)",
          .size = icon_button_size::SMALL,
          .iconSize = metric::ICON,
        };
        const ImGuiWindow *window = frame.frame([&] {
            ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y));
            (void) icon_button("focus", focus);
        });
        CHECK(recorded(frame, "focus").bounds == rect::at(origin, math::vec2(24.0f, 24.0f)));
        const rect icon = kit_test::vertex_bounds(
          kit_test::window_draw_list(window),
          colour_of(frame, colour_token::BODY_TEXT)
        );
        CHECK(icon.min.x >= origin.x + 5.0f - 1.0f);
        CHECK(icon.max.x <= origin.x + 19.0f + 1.0f);
        CHECK(icon.min.y >= origin.y + 5.0f - 1.0f);
        CHECK(icon.max.y <= origin.y + 19.0f + 1.0f);
        const toggle_props grid = {
          .icon = "view.grid",
          .label = "Grid",
          .size = icon_button_size::SMALL,
          .iconSize = metric::ICON,
          .on = true,
        };
        (void) frame.frame([&] {
            (void) toggle("grid", grid);
        });
        CHECK(recorded(frame, "grid").bounds.size() == math::vec2(24.0f, 24.0f));
    }

    TEST_CASE("toggle - off is a ghost icon, on takes the tone's soft fill and text in every state") {
        kit_test::kit_test_frame frame;
        struct expected_tone {
            tone emphasis = tone::ACCENT;
            tone_colours on = {};
            colour_token hovered = colour_token::CLEAR;
            colour_token held = colour_token::CLEAR;
        };
        const std::array<expected_tone, 3> tones = {{
            {tone::ACCENT, {colour_token::ACCENT_SOFT, colour_token::CLEAR, colour_token::ACCENT_TEXT},
              colour_token::SELECTED_HOVERED, colour_token::SELECTED_HELD},
            {tone::PLAY, {colour_token::PLAY_SOFT, colour_token::CLEAR, colour_token::PLAY_TEXT},
              colour_token::PLAY_HOVERED, colour_token::PLAY_HELD},
            {tone::PERSIST, {colour_token::PERSIST_SOFT, colour_token::CLEAR, colour_token::PERSIST},
              colour_token::PERSIST_HOVERED, colour_token::PERSIST_HELD},
        }};
        for (const expected_tone &expected : tones) {
            CAPTURE(to_string(expected.emphasis));
            const toggle_props on = {
              .icon = "tool.move",
              .label = "Move (W)",
              .emphasis = expected.emphasis,
              .on = true,
            };
            const ImGuiWindow *window = frame_in(frame, item_state_flags::NONE, [&] {
                (void) toggle("move", on, rect::at(math::vec2(50.0f, 50.0f), math::vec2(28.0f, 26.0f)));
            });
            CHECK(tokens_of(recorded(frame, "move")) == expected.on);
            const ImDrawList &drawList = kit_test::window_draw_list(window);
            const rect fill = kit_test::vertex_bounds(drawList, colour_of(frame, expected.on.fill));
            CHECK(kit_test::near(fill, rect::at(math::vec2(50.0f, 50.0f), math::vec2(28.0f, 26.0f))));
            (void) frame_in(frame, HOVERED, [&] {
                (void) toggle("move", on);
            });
            CHECK(recorded(frame, "move").fill == expected.hovered);
            (void) frame_in(frame, HELD, [&] {
                (void) toggle("move", on);
            });
            CHECK(recorded(frame, "move").fill == expected.held);
        }
        (void) frame.frame([] {
            (void) toggle("rotate", {.icon = "tool.rotate", .label = "Rotate (E)"});
        });
        CHECK(tokens_of(recorded(frame, "rotate")) == tone_colours{colour_token::CLEAR, colour_token::CLEAR,
          colour_token::BODY_TEXT});
        CHECK(frame.kit().record().text_of(recorded(frame, "rotate")) == "Rotate (E)");
    }

    TEST_CASE("toggle - a labelled toggle fits its label and draws it, a press reports the press") {
        const fixed_text_metrics metrics;
        const token_set tokens = make_token_set(kit_test::builtin("Midnight"));
        const toggle_props labelled = {.icon = "tool.scale", .label = "Scale", .on = true, .showLabel = true};
        const math::vec2 labelledSize = measure(labelled, metrics, tokens);
        CHECK(labelledSize.x == doctest::Approx(10.0f + 16.0f + 6.0f + 5.0f * CELL + 10.0f));
        CHECK(labelledSize.y == 26.0f);
        const toggle_props text = {.label = "2D", .showLabel = true};
        CHECK(measure(text, metrics, tokens).x == doctest::Approx(10.0f + 2.0f * CELL + 10.0f));

        kit_test::kit_test_frame frame;
        frame.kit().set_metrics(&metrics);
        bool pressed = false;
        click(frame, math::vec2(30.0f, 20.0f), [&] {
            (void) frame.frame([&] {
                ImGui::SetCursorScreenPos(ImVec2(20.0f, 10.0f));
                pressed = toggle("scale", labelled) || pressed;
            });
        });
        CHECK(pressed);
        CHECK(frame.kit().record().text_of(recorded(frame, "scale")) == "Scale");
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("regression - a toggle under the pointer respects disabled state, resizing and a covering window") {
        kit_test::kit_test_frame frame;
        const rect bounds = rect::at(math::vec2(40.0f, 40.0f), math::vec2(28.0f, 26.0f));
        const toggle_props props = {.icon = "play.pause", .label = "Pause", .emphasis = tone::PLAY, .on = true};
        const auto drawToggle = [&](bool disabled) {
            const disabled_scope off(disabled);
            CHECK_FALSE(toggle("pause", props, bounds));
        };
        frame.set_mouse(bounds.centre(), false);
        (void) frame.frame([] {});
        (void) frame.frame([&] { drawToggle(false); });
        CHECK(ImGui::GetMouseCursor() == ImGuiMouseCursor_Hand);
        (void) frame.frame([&] { drawToggle(true); });
        CHECK(ImGui::GetMouseCursor() == ImGuiMouseCursor_NotAllowed);
        CHECK_FALSE(recorded(frame, "pause").has(item_state_flags::HOVERED));
        (void) frame.frame([&] {
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
            drawToggle(false);
        });
        CHECK(ImGui::GetMouseCursor() == ImGuiMouseCursor_ResizeEW);

        // ImGui chooses the hovered window from the previous frame.
        const auto covered = [&] {
            drawToggle(false);
            ImGui::SetNextWindowPos(ImVec2(20.0f, 20.0f));
            ImGui::SetNextWindowSize(ImVec2(80.0f, 80.0f));
            (void) ImGui::Begin("Cover", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
            ImGui::End();
        };
        (void) frame.frame(covered);
        (void) frame.frame(covered);
        CHECK_FALSE(recorded(frame, "pause").has(item_state_flags::HOVERED));
        CHECK(ImGui::GetMouseCursor() == ImGuiMouseCursor_Arrow);
    }

    TEST_CASE("regression - a checkbox shows the hand, the forbidden sign disabled, the arrow read-only or covered") {
        kit_test::kit_test_frame frame;
        const rect bounds = rect::at(math::vec2(40.0f, 40.0f), math::vec2(14.0f, 14.0f));
        const auto pointer = [&](pointer_setting setting, field_mark_flags marks) {
            return pointer_over(frame, bounds.centre(), setting, [&] {
                (void) checkbox("enabled", {.name = "Enabled", .marks = marks}, bounds);
            });
        };
        constexpr field_mark_flags NONE = field_mark_flags::NONE;
        constexpr field_mark_flags READ_ONLY = field_mark_flags::READ_ONLY;
        CHECK(pointer(pointer_setting::PLAIN, NONE) == ImGuiMouseCursor_Hand);
        CHECK(pointer(pointer_setting::DISABLED, NONE) == ImGuiMouseCursor_NotAllowed);
        CHECK(pointer(pointer_setting::RESIZING, NONE) == ImGuiMouseCursor_ResizeEW);
        CHECK(pointer(pointer_setting::COVERED, NONE) == ImGuiMouseCursor_Arrow);
        // A read-only box can be seen, never changed: no hand, but disabled it still says why.
        CHECK(pointer(pointer_setting::PLAIN, READ_ONLY) == ImGuiMouseCursor_Arrow);
        CHECK(pointer(pointer_setting::DISABLED, READ_ONLY) == ImGuiMouseCursor_NotAllowed);
        // Away from it, nothing.
        frame.set_mouse(math::vec2(400.0f, 400.0f), false);
        (void) frame.frame([&] {
            (void) checkbox("enabled", {.name = "Enabled"}, bounds);
        });
        CHECK(ImGui::GetMouseCursor() == ImGuiMouseCursor_Arrow);
    }

    TEST_CASE("regression - a pin shows the hand, the forbidden sign disabled, the arrow covered by a wider pin") {
        kit_test::kit_test_frame frame;
        const rect bounds = rect::at(math::vec2(40.0f, 40.0f), math::vec2(20.0f, 20.0f));
        const auto pointer = [&](pointer_setting setting, bool covered) {
            return pointer_over(frame, bounds.centre(), setting, [&] {
                (void) pin_toggle("pin", {.label = "Pin", .covered = covered}, bounds);
            });
        };
        CHECK(pointer(pointer_setting::PLAIN, false) == ImGuiMouseCursor_Hand);
        CHECK(pointer(pointer_setting::DISABLED, false) == ImGuiMouseCursor_NotAllowed);
        CHECK(pointer(pointer_setting::RESIZING, false) == ImGuiMouseCursor_ResizeEW);
        CHECK(pointer(pointer_setting::COVERED, false) == ImGuiMouseCursor_Arrow);
        // A covered pin never presses.
        CHECK(pointer(pointer_setting::PLAIN, true) == ImGuiMouseCursor_Arrow);
        CHECK(pointer(pointer_setting::DISABLED, true) == ImGuiMouseCursor_NotAllowed);
    }

    TEST_CASE("regression - a button dropdown shows the hand and the forbidden sign, a field dropdown the arrow") {
        kit_test::kit_test_frame frame;
        const rect bounds = rect::at(math::vec2(40.0f, 40.0f), math::vec2(120.0f, 26.0f));
        const auto pointer = [&](pointer_setting setting, dropdown_look look) {
            return pointer_over(frame, bounds.centre(), setting, [&] {
                (void) dropdown("mode", {.label = "Mode", .value = "Lit", .look = look}, bounds);
            });
        };
        CHECK(pointer(pointer_setting::PLAIN, dropdown_look::BUTTON) == ImGuiMouseCursor_Hand);
        CHECK(pointer(pointer_setting::DISABLED, dropdown_look::BUTTON) == ImGuiMouseCursor_NotAllowed);
        CHECK(pointer(pointer_setting::RESIZING, dropdown_look::BUTTON) == ImGuiMouseCursor_ResizeEW);
        CHECK(pointer(pointer_setting::COVERED, dropdown_look::BUTTON) == ImGuiMouseCursor_Arrow);
        // A field dropdown is a field, as a combo box is.
        CHECK(pointer(pointer_setting::PLAIN, dropdown_look::FIELD) == ImGuiMouseCursor_Arrow);
        CHECK(pointer(pointer_setting::DISABLED, dropdown_look::FIELD) == ImGuiMouseCursor_Arrow);
    }

    TEST_CASE("segmented - its items show the hand, the forbidden sign disabled, and nothing under another window") {
        kit_test::kit_test_frame frame;
        const std::array<segment_item, 2> items = {{{"tool.select", "Select (Q)"}, {"tool.move", "Move (W)"}}};
        const rect bounds = rect::at(math::vec2(40.0f, 40.0f), math::vec2(62.0f, 30.0f));
        const math::vec2 first(bounds.min.x + 16.0f, bounds.centre().y);
        const auto pointer = [&](pointer_setting setting) {
            return pointer_over(frame, first, setting, [&] {
                (void) segmented("tools", {.items = items, .selected = 1}, bounds);
            });
        };
        CHECK(pointer(pointer_setting::PLAIN) == ImGuiMouseCursor_Hand);
        CHECK(pointer(pointer_setting::DISABLED) == ImGuiMouseCursor_NotAllowed);
        CHECK(pointer(pointer_setting::RESIZING) == ImGuiMouseCursor_ResizeEW);
        CHECK(pointer(pointer_setting::COVERED) == ImGuiMouseCursor_Arrow);
    }

    TEST_CASE("segmented - the tools group is 152 x 30 and the play group 146 x 30, the selected item is on") {
        const fixed_text_metrics metrics;
        const token_set tokens = make_token_set(kit_test::builtin("Midnight"));
        const std::array<segment_item, 5> tools = {{
            {"tool.select", "Select (Q)"}, {"tool.move", "Move (W)"}, {"tool.rotate", "Rotate (E)"},
            {"tool.scale", "Scale (R)"}, {"tool.rect", "Rect (T)"},
        }};
        const segmented_props toolProps = {.items = tools, .selected = 1};
        CHECK(measure(toolProps, metrics, tokens) == math::vec2(152.0f, 30.0f));
        const std::array<segment_item, 4> play = {{
            {"play.play", "Play"}, {"play.pause", "Pause"}, {"play.step", "Step"}, {"play.stop", "Stop"},
        }};
        const segmented_props playProps = {.items = play, .selected = 9, .size = icon_button_size::PLAY};
        CHECK(measure(playProps, metrics, tokens) == math::vec2(146.0f, 30.0f));
        const row_arrangement placed = arrange(toolProps, rect::at(math::vec2(10.0f, 0.0f), math::vec2(152.0f, 30.0f)),
          metrics, tokens);
        REQUIRE(placed.count == 5);
        CHECK(placed.box(0) == slot_box{12.0f, 28.0f});
        CHECK(placed.box(4) == slot_box{132.0f, 28.0f});
        CHECK(measure(segmented_props{}, metrics, tokens) == math::vec2(4.0f, 30.0f));

        kit_test::kit_test_frame frame;
        std::optional<usize> chosen = std::nullopt;
        u32 itemId = 0;
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                ImGui::SetCursorScreenPos(ImVec2(10.0f, 10.0f));
                const std::optional<usize> pressed = segmented("tools", toolProps);
                if (pressed.has_value()) {
                    chosen = pressed;
                }
                const id_scope ids("tools");
                itemId = widget_id("3");
            });
        };
        click(frame, math::vec2(12.0f + 3.0f * 30.0f + 10.0f, 20.0f), draw);
        CHECK(chosen == std::optional<usize>(3));
        CHECK(ImGui::GetMouseCursor() == ImGuiMouseCursor_Hand);
        const frame_record &record = frame.kit().record();
        CHECK(record.count(widget_kind::SEGMENTED) == 1);
        CHECK(record.count(widget_kind::TOGGLE) == 5);
        const record_item *third = record.find_id(itemId);
        REQUIRE(third != nullptr);
        CHECK(third->bounds == rect::at(math::vec2(102.0f, 12.0f), math::vec2(28.0f, 26.0f)));
        const record_item &track = recorded(frame, "tools");
        CHECK(track.bounds == rect::at(math::vec2(10.0f, 10.0f), math::vec2(152.0f, 30.0f)));
        CHECK(track.fill == colour_token::SUNKEN);
        CHECK_FALSE(track.has(item_state_flags::INTERACTIVE));
        // The selected item is on; the track is never hovered, its items are.
        usize on = 0;
        for (const record_item &item : record.items()) {
            if (item.kind == widget_kind::TOGGLE && item.fill == colour_token::ACCENT_SOFT) {
                ++on;
            }
        }
        CHECK(on == 1);
        CHECK_FALSE(track.has(item_state_flags::HOVERED));
    }

    TEST_CASE("checkbox - a 14 px box, ticked in accent, its label at GAP_CHECK, the whole row clickable") {
        const fixed_text_metrics metrics;
        const token_set tokens = make_token_set(kit_test::builtin("Midnight"));
        CHECK(measure(checkbox_props{}, metrics, tokens) == math::vec2(14.0f, 14.0f));
        const math::vec2 labelled = measure(checkbox_props{.label = "Grid"}, metrics, tokens);
        CHECK(labelled.x == doctest::Approx(14.0f + 5.0f + 4.0f * CELL));
        CHECK(labelled.y == 22.0f);

        kit_test::kit_test_frame frame;
        frame.kit().set_metrics(&metrics);
        const math::vec2 origin(30.0f, 30.0f);
        bool checked = false;
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y));
                if (checkbox("grid", {.label = "Grid", .checked = checked})) {
                    checked = !checked;
                }
            });
        };
        frame.set_mouse(math::vec2(500.0f, 500.0f), false);
        draw();
        CHECK(tokens_of(recorded(frame, "grid")) == tone_colours{colour_token::SUNKEN, colour_token::CONTROL_LINE,
          colour_token::BODY_TEXT});
        CHECK(frame.kit().record().text_of(recorded(frame, "grid")) == "Grid");
        // A click on the label ticks it.
        click(frame, origin + math::vec2(14.0f + 5.0f + 10.0f, 11.0f), draw);
        CHECK(checked);
        frame.set_mouse(math::vec2(500.0f, 500.0f), false);
        const ImGuiWindow *window = frame.frame([&] {
            ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y));
            (void) checkbox("grid", {.label = "Grid", .checked = true});
        });
        CHECK(tokens_of(recorded(frame, "grid")) == tone_colours{colour_token::ACCENT_FILL, colour_token::ACCENT_FILL,
          colour_token::ACCENT_FILL_TEXT});
        // The box is centred in the 22 px row; the tick lies inside it.
        const ImDrawList &drawList = kit_test::window_draw_list(window);
        const rect box = rect::at(math::vec2(origin.x, origin.y + 4.0f), math::vec2(14.0f, 14.0f));
        const rect tick = kit_test::vertex_bounds(drawList, colour_of(frame, colour_token::ACCENT_FILL_TEXT));
        CHECK(tick.min.x >= box.min.x);
        CHECK(tick.max.x <= box.max.x);
        CHECK(tick.min.y >= box.min.y);
        CHECK(tick.max.y <= box.max.y);

        // Hovered and held looks of both states.
        (void) frame_in(frame, HOVERED, [] {
            (void) checkbox("clear", {.checked = false});
            (void) checkbox("ticked", {.checked = true});
        });
        CHECK(recorded(frame, "clear").line == colour_token::FAINT);
        CHECK(recorded(frame, "ticked").fill == colour_token::ACCENT_HOVERED);
        (void) frame_in(frame, HELD, [] {
            (void) checkbox("clear", {.checked = false});
            (void) checkbox("ticked", {.checked = true});
        });
        CHECK(recorded(frame, "clear").fill == colour_token::SUNKEN_HELD);
        CHECK(recorded(frame, "ticked").fill == colour_token::ACCENT_HELD);
        // Disabled, ticked: a control fill, the dimmed edge and a dimmed tick; clear: sunken with the dimmed edge.
        (void) frame.frame([] {
            const disabled_scope disabled(true);
            (void) checkbox("ticked", {.label = "Gizmos", .checked = true});
            (void) checkbox("clear", {.label = "Bounds", .checked = false});
        });
        CHECK(tokens_of(recorded(frame, "ticked")) == tone_colours{colour_token::CONTROL, colour_token::DISABLED_LINE,
          colour_token::DISABLED_TEXT});
        CHECK(tokens_of(recorded(frame, "clear")) == tone_colours{colour_token::SUNKEN, colour_token::DISABLED_LINE,
          colour_token::DISABLED_TEXT});
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("pin_toggle - 20 x 20: an outline pin in faint off, a filled pin in persist on persistSoft") {
        kit_test::kit_test_frame frame;
        const math::vec2 origin(310.0f, 40.0f);
        const ImGuiWindow *window = frame.frame([&] {
            ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y));
            (void) pin_toggle("pin", {.label = "Persist position (off)"});
        });
        const record_item &off = recorded(frame, "pin");
        CHECK(off.kind == widget_kind::PIN_TOGGLE);
        CHECK(off.bounds == rect::at(origin, math::vec2(20.0f, 20.0f)));
        CHECK(tokens_of(off) == tone_colours{colour_token::CLEAR, colour_token::CLEAR, colour_token::FAINT});
        CHECK(frame.kit().record().text_of(off) == "Persist position (off)");
        // The 13 px icon sits 3 px in.
        const ImDrawList &drawList = kit_test::window_draw_list(window);
        const rect icon = kit_test::vertex_bounds(drawList, colour_of(frame, colour_token::FAINT));
        CHECK(icon.min.x >= origin.x + 3.0f - 1.0f);
        CHECK(icon.max.x <= origin.x + 16.0f + 1.0f);
        (void) frame_in(frame, HOVERED, [] {
            (void) pin_toggle("off", {});
            (void) pin_toggle("on", {.on = true});
        });
        CHECK(tokens_of(recorded(frame, "off")) == tone_colours{colour_token::GHOST_HOVERED, colour_token::CLEAR,
          colour_token::MUTED});
        CHECK(tokens_of(recorded(frame, "on")) == tone_colours{colour_token::PERSIST_HOVERED, colour_token::CLEAR,
          colour_token::PERSIST});
        (void) frame_in(frame, HELD, [] {
            (void) pin_toggle("on", {.on = true});
        });
        CHECK(recorded(frame, "on").fill == colour_token::PERSIST_HELD);
        // The Persist table's remove button: the on look with another icon.
        const ImGuiWindow *removeWindow = frame.frame([] {
            (void) pin_toggle("remove", {.icon = "action.remove", .on = true});
        });
        const ImDrawList &removeList = kit_test::window_draw_list(removeWindow);
        CHECK(kit_test::count_vertices(removeList, colour_of(frame, colour_token::PERSIST)) > 0);
        bool pressed = false;
        click(frame, origin + math::vec2(10.0f, 10.0f), [&] {
            (void) frame.frame([&] {
                ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y));
                pressed = pin_toggle("pin", {.on = true}) || pressed;
            });
        });
        CHECK(pressed);
    }

    TEST_CASE("badge, dot, label and separator - passive, recorded with their tokens and texts") {
        const fixed_text_metrics metrics;
        const token_set tokens = make_token_set(kit_test::builtin("Midnight"));
        const math::vec2 badgeSize = measure(badge_props{.text = "4"}, metrics, tokens);
        CHECK(badgeSize.x == doctest::Approx(6.0f + 10.0f * 0.6f + 6.0f));
        CHECK(badgeSize.y == 15.0f);
        CHECK(measure(dot_props{}, metrics, tokens) == math::vec2(6.0f, 6.0f));
        CHECK(measure(dot_props{colour_token::ONLINE, metric::STATUS_DOT}, metrics, tokens) == math::vec2(7.0f, 7.0f));
        CHECK(measure(label_props{.text = "abc", .role = type_role::CAPTION}, metrics, tokens) ==
          metrics.measure(type_role::CAPTION, "abc"));
        CHECK(measure(separator_props{}, metrics, tokens) == math::vec2(1.0f, 20.0f));
        CHECK(measure(separator_props{separator_direction::HORIZONTAL}, metrics, tokens) == math::vec2(0.0f, 1.0f));

        kit_test::kit_test_frame frame;
        frame.kit().set_metrics(&metrics);
        const ImGuiWindow *window = frame.frame([] {
            badge({.text = "4"});
            badge({.text = "1", .emphasis = tone::PLAY});
            badge({.text = "3", .emphasis = tone::NONE});
            dot({colour_token::ONLINE, metric::STATUS_DOT});
            label({.text = "changed by play", .role = type_role::CAPTION, .colour = colour_token::FAINT});
            const rect narrow = rect::at(math::vec2(400.0f, 400.0f), math::vec2(20.0f, 15.0f));
            label({.text = "a label far wider than its box"}, narrow);
            separator();
            separator({separator_direction::HORIZONTAL});
            const disabled_scope disabled(true);
            label({.text = "disabled", .colour = colour_token::STRONG});
        });
        const std::span<const record_item> items = frame.kit().record().items();
        REQUIRE(items.size() == 9);
        CHECK(items[0].kind == widget_kind::BADGE);
        CHECK(tokens_of(items[0]) == tone_colours{colour_token::PERSIST_SOFT, colour_token::CLEAR,
          colour_token::PERSIST});
        CHECK(frame.kit().record().text_of(items[0]) == "4");
        CHECK(tokens_of(items[1]) == tone_colours{colour_token::PLAY_SOFT, colour_token::CLEAR,
          colour_token::PLAY_TEXT});
        CHECK(tokens_of(items[2]) == tone_colours{colour_token::CONTROL, colour_token::CLEAR, colour_token::MUTED});
        for (const record_item &item : items) {
            CHECK(item.id == 0);
            CHECK_FALSE(item.has(item_state_flags::INTERACTIVE));
        }
        CHECK(items[3].kind == widget_kind::DOT);
        const ImDrawList &drawList = kit_test::window_draw_list(window);
        CHECK(kit_test::vertex_bounds(drawList, colour_of(frame, colour_token::ONLINE)).width() <= 8.0f);
        CHECK(items[4].kind == widget_kind::LABEL);
        CHECK(items[4].text == colour_token::FAINT);
        CHECK(items[4].role == type_role::CAPTION);
        CHECK(frame.kit().record().text_of(items[5]) == "a label far wider than its box");
        CHECK(items[6].kind == widget_kind::SEPARATOR);
        CHECK(items[6].bounds.size() == math::vec2(1.0f, 20.0f));
        CHECK(items[6].fill == colour_token::CONTROL_LINE);
        CHECK(items[7].bounds.size() == math::vec2(800.0f, 1.0f));
        CHECK(items[7].fill == colour_token::LINE2);
        CHECK(items[8].text == colour_token::DISABLED_TEXT);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("dropdown - a button with the value and a chevron, open in a look of its own, the field fills its line") {
        const fixed_text_metrics metrics;
        const token_set tokens = make_token_set(kit_test::builtin("Midnight"));
        const dropdown_props layout = {.label = "Layout", .value = "Default"};
        CHECK(measure(layout, metrics, tokens) ==
          measure(button_props{.label = "Layout", .detail = "Default", .dropdown = true}, metrics, tokens));
        const dropdown_props space = {.value = "World", .look = dropdown_look::FIELD, .height = control_height::TINY};
        const math::vec2 spaceSize = measure(space, metrics, tokens);
        CHECK(spaceSize.x == doctest::Approx(6.0f + 5.0f * CELL + 6.0f + 10.0f + 6.0f));
        CHECK(spaceSize.y == 22.0f);

        kit_test::kit_test_frame frame;
        frame.kit().set_metrics(&metrics);
        const ImGuiWindow *window = frame.frame([&] {
            (void) dropdown("layout", layout);
            (void) dropdown("open", {.label = "Layout", .value = "Default", .open = true});
            (void) dropdown("space", space);
            (void) dropdown("space_open", {.value = "World", .look = dropdown_look::FIELD, .open = true});
        });
        const record_item &closed = recorded(frame, "layout");
        CHECK(closed.kind == widget_kind::DROPDOWN);
        CHECK(closed.fill == colour_token::CONTROL);
        CHECK(frame.kit().record().text_of(closed) == "Layout Default");
        // Open (3.16.12): the hovered fill inside an edge in the focus ring's accent; before, the held look.
        constexpr tone_colours BUTTON_OPEN = {
            colour_token::CONTROL_HOVERED, colour_token::FOCUS_RING, colour_token::BODY_TEXT,
        };
        CHECK(tokens_of(recorded(frame, "open")) == BUTTON_OPEN);
        const record_item &field = recorded(frame, "space");
        CHECK(field.bounds.width() == 800.0f);
        CHECK(tokens_of(field) == tone_colours{colour_token::SUNKEN, colour_token::CONTROL_LINE, colour_token::STRONG});
        // The field takes a borderless control's hover fill while open (phase 5): sunken inside the accent edge was
        // almost the closed field with the keyboard's focus ring.
        constexpr tone_colours FIELD_OPEN = {
            colour_token::GHOST_HOVERED, colour_token::FOCUS_RING, colour_token::STRONG,
        };
        CHECK(tokens_of(recorded(frame, "space_open")) == FIELD_OPEN);
        // The field's chevron (muted) sits at its right end.
        const theme_colour muted = colour_of(frame, colour_token::MUTED);
        const rect chevron = kit_test::vertex_bounds(kit_test::window_draw_list(window), muted);
        CHECK(chevron.max.x <= 800.0f - 6.0f + 1.0f);
        CHECK(chevron.min.x >= 800.0f - 6.0f - 10.0f - 1.0f);
        // Pressed, open or not, the press shows in the held fill: the button's CONTROL_HELD, the field's SUNKEN_HELD
        // (as a clear checkbox's box; before, the field stayed sunken, so pressing it open showed nothing and open
        // looked as pressed). Open keeps its accent edge; disabled, open shows nothing.
        (void) frame_in(frame, HELD, [&] {
            (void) dropdown("open", {.label = "Layout", .value = "Default", .open = true});
            (void) dropdown("space", space);
            (void) dropdown("space_open", {.value = "World", .look = dropdown_look::FIELD, .open = true});
        });
        constexpr tone_colours BUTTON_OPEN_HELD = {
            colour_token::CONTROL_HELD, colour_token::FOCUS_RING, colour_token::BODY_TEXT,
        };
        CHECK(tokens_of(recorded(frame, "open")) == BUTTON_OPEN_HELD);
        constexpr tone_colours FIELD_HELD = {colour_token::SUNKEN_HELD, colour_token::ACCENT, colour_token::STRONG};
        CHECK(tokens_of(recorded(frame, "space")) == FIELD_HELD);
        constexpr tone_colours FIELD_OPEN_HELD = {
            colour_token::SUNKEN_HELD, colour_token::FOCUS_RING, colour_token::STRONG,
        };
        CHECK(tokens_of(recorded(frame, "space_open")) == FIELD_OPEN_HELD);
        (void) frame.frame([] {
            const disabled_scope disabled(true);
            (void) dropdown("open", {.label = "Layout", .value = "Default", .open = true});
            (void) dropdown("space_open", {.value = "World", .look = dropdown_look::FIELD, .open = true});
        });
        constexpr tone_colours BUTTON_DISABLED = {
            colour_token::CONTROL, colour_token::DISABLED_LINE, colour_token::DISABLED_TEXT,
        };
        CHECK(tokens_of(recorded(frame, "open")) == BUTTON_DISABLED);
        constexpr tone_colours FIELD_DISABLED = {
            colour_token::SUNKEN, colour_token::DISABLED_LINE, colour_token::DISABLED_TEXT,
        };
        CHECK(tokens_of(recorded(frame, "space_open")) == FIELD_DISABLED);
        bool pressed = false;
        click(frame, math::vec2(20.0f, 10.0f), [&] {
            (void) frame.frame([&] {
                pressed = dropdown("layout", layout) || pressed;
            });
        });
        CHECK(pressed);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("button - open draws an open dropdown's look in its tone, its held fill pressed, disabled as disabled") {
        // The opener of a popup that is up (a persist-toned one, as the round 1 Persist pill was) is drawn as an open
        // dropdown (3.16.12, S2): its tone's hovered fill inside an edge in its tone's own colour, doubled by a ring
        // outside (never the accent beside the tone's hue: orange around green in Autumn, the v8 images); a plain one
        // inside the focus ring's accent edge; pressed, its held fill.
        kit_test::kit_test_frame frame;
        const button_props pill = {.label = "Persist", .detail = "4", .emphasis = tone::PERSIST, .open = true};
        const button_props plain = {.label = "Layout", .open = true};
        (void) frame.frame([&] {
            (void) button("pill", pill);
            (void) button("closed", {.label = "Persist", .detail = "4", .emphasis = tone::PERSIST});
            (void) button("plain", plain);
        });
        CHECK(tokens_of(recorded(frame, "closed")) ==
          tone_colours{colour_token::PERSIST_SOFT, colour_token::PERSIST, colour_token::PERSIST});
        CHECK(tokens_of(recorded(frame, "pill")) ==
          tone_colours{colour_token::PERSIST_HOVERED, colour_token::PERSIST, colour_token::PERSIST});
        CHECK(tokens_of(recorded(frame, "plain")) ==
          tone_colours{colour_token::CONTROL_HOVERED, colour_token::FOCUS_RING, colour_token::BODY_TEXT});
        (void) frame_in(frame, HELD, [&] {
            (void) button("pill", pill);
            (void) button("plain", plain);
        });
        CHECK(tokens_of(recorded(frame, "pill")) ==
          tone_colours{colour_token::PERSIST_HELD, colour_token::PERSIST, colour_token::PERSIST});
        CHECK(tokens_of(recorded(frame, "plain")) ==
          tone_colours{colour_token::CONTROL_HELD, colour_token::FOCUS_RING, colour_token::BODY_TEXT});
        // Drawn: the open pill's persist reaches a pixel further out than a closed pill's edge on every side (the
        // ring), with no accent anywhere.
        const rect bounds = rect::at(math::vec2(100.0f, 100.0f), math::vec2(120.0f, 26.0f));
        const button_props closedPill = {.label = "Persist", .detail = "4", .emphasis = tone::PERSIST};
        for (const std::string_view theme : kit_test::builtin_theme_names()) {
            CAPTURE(theme);
            frame.kit().apply_theme(kit_test::builtin(theme));
            const theme_colour persist = colour_of(frame, colour_token::PERSIST);
            const theme_colour accent = colour_of(frame, colour_token::FOCUS_RING);
            const ImGuiWindow *open = frame.frame([&] { (void) button("pill", pill, bounds); });
            const rect ring = kit_test::vertex_bounds(kit_test::window_draw_list(open), persist);
            if (accent != persist) {
                CHECK(kit_test::count_vertices(kit_test::window_draw_list(open), accent) == 0);
            }
            const ImGuiWindow *closed = frame.frame([&] { (void) button("pill", closedPill, bounds); });
            const rect edge = kit_test::vertex_bounds(kit_test::window_draw_list(closed), persist);
            REQUIRE_FALSE(edge.empty());
            CHECK(ring.min.x <= edge.min.x - 0.99f);
            CHECK(ring.min.y <= edge.min.y - 0.99f);
            CHECK(ring.max.x >= edge.max.x + 0.99f);
            CHECK(ring.max.y >= edge.max.y + 0.99f);
        }
        (void) frame.frame([&] {
            const disabled_scope disabled(true);
            (void) button("pill", pill);
        });
        CHECK(tokens_of(recorded(frame, "pill")) ==
          tone_colours{colour_token::CONTROL, colour_token::DISABLED_LINE, colour_token::DISABLED_TEXT});
    }

    TEST_CASE("dropdown - open differs from closed at rest and under the pointer in every built-in, as drawn") {
        // 3.16.12: an open dropdown took the held look, which the plain family's held step had moved between rest and
        // hovered: Midnight's open #2b3343 lay 4.30 from its closed #2a2e36, Deep Ocean's 4.07, with the same edge.
        // Open now draws the hovered fill and an edge in the accent: apart from a closed one at rest by a fill at
        // least 8 away or a visible accent edge (here always the edge: at least 3:1 on the fill and the panel, as a
        // control's boundary needs, and far from the closed edge), and from a closed one hovered by the edge. The
        // button's fill branch holds in Autumn, Aurora and High contrast (BUTTON_FILL_APART, the open fill's CIEDE2000
        // from the closed one's per built-in); the field's fill stays sunken, so it rests on the edge alone. Pressed,
        // open or not, a dropdown takes its held fill (a FIELD the ghost's, as a clear checkbox's box): before, a
        // FIELD stayed sunken pressed, so open looked as pressed and a press on an open field showed nothing.
        constexpr f64 FILL_APART = 8.0;
        constexpr f64 EDGE_APART = 8.0;
        constexpr std::array<f64, 6> BUTTON_FILL_APART = {7.915, 10.190, 7.386, 13.395, 7.438, 36.345};
        static_assert(BUTTON_FILL_APART.size() == BUILT_INS.size(), "one figure per built-in theme");
        const rect bounds = rect::at(math::vec2(100.0f, 100.0f), math::vec2(180.0f, 26.0f));
        struct drawn_look {
            theme_colour fill = {};
            theme_colour edge = {};
            usize edgeVertices = 0;
            usize accentVertices = 0;
            rect accentBounds = {};
        };
        kit_test::kit_test_frame frame;
        for (usize themeIndex = 0; themeIndex < BUILT_INS.size(); ++themeIndex) {
            const std::string_view name = BUILT_INS[themeIndex];
            CAPTURE(name);
            frame.kit().apply_theme(kit_test::builtin(name));
            const token_set &tokens = frame.kit().tokens();
            const theme_colour &accent = tokens.colour(colour_token::ACCENT);
            const theme_colour &panel = tokens.colour(colour_token::PANEL);
            CHECK(tokens.colour(colour_token::FOCUS_RING) == accent);
            for (const dropdown_look shape : {dropdown_look::BUTTON, dropdown_look::FIELD}) {
                CAPTURE(static_cast<u32>(shape));
                const auto draw = [&](item_state_flags look, bool open) {
                    const ImDrawList &drawList = kit_test::window_draw_list(frame_in(frame, look, [&] {
                        const dropdown_props props = {
                          .label = "Layout",
                          .value = "Default",
                          .look = shape,
                          .open = open,
                        };
                        (void) dropdown("layout", props, bounds);
                    }));
                    const record_item &item = recorded(frame, "layout");
                    drawn_look drawn = {};
                    drawn.fill = tokens.colour(item.fill);
                    drawn.edge = tokens.colour(item.line);
                    const std::map<ImU32, usize> colours = opaque_colours_inside(drawList, bounds);
                    CHECK(vertices_of(colours, drawn.fill) > 0);
                    drawn.edgeVertices = vertices_of(colours, drawn.edge);
                    drawn.accentVertices = kit_test::count_vertices(drawList, accent);
                    drawn.accentBounds = kit_test::vertex_bounds(drawList, accent);
                    return drawn;
                };
                const drawn_look rest = draw(item_state_flags::NONE, false);
                const drawn_look hovered = draw(HOVERED, false);
                const drawn_look open = draw(item_state_flags::NONE, true);
                const drawn_look openHovered = draw(HOVERED, true);
                const drawn_look held = draw(HELD, false);
                const drawn_look openHeld = draw(HELD, true);
                CAPTURE(to_string(rest.fill));
                CAPTURE(to_string(open.fill));
                CAPTURE(to_string(held.fill));
                // Only the open look draws the accent, as its edge all round: the stroke inside the dropdown, its
                // anti-aliased fringe a pixel out.
                CHECK(rest.accentVertices == 0);
                CHECK(hovered.accentVertices == 0);
                CHECK(open.edge == accent);
                CHECK(open.edgeVertices > 0);
                CHECK(kit_test::near(open.accentBounds, bounds.inset(-1.0f), 0.01f));
                // The pointer over an open dropdown changes nothing: it is already in its hovered fill (a FIELD in a
                // borderless control's, as its own hover is an edge on an unchanged box).
                CHECK(openHovered.fill == open.fill);
                CHECK(openHovered.edge == open.edge);
                const bool field = shape == dropdown_look::FIELD;
                CHECK(open.fill == (field ? tokens.colour(colour_token::GHOST_HOVERED) : hovered.fill));
                // A visible accent edge: 3:1 on the fill inside it and on the panel around it, far from both closed
                // edges.
                const bool visibleEdge = theme_contrast_ratio(accent, open.fill) >= MIN_ICON_CONTRAST &&
                  theme_contrast_ratio(accent, panel) >= MIN_ICON_CONTRAST &&
                  theme_colour_difference(accent, rest.edge) >= EDGE_APART;
                CHECK(visibleEdge);
                CHECK(theme_colour_difference(open.edge, hovered.edge) >= EDGE_APART);
                // Pressed, open or not: the held fill, visibly apart from the open and the closed fills.
                CHECK(openHeld.fill == held.fill);
                CHECK(openHeld.edge == accent);
                CHECK(theme_colour_difference(held.fill, open.fill) >= MIN_STATE_STEP);
                CHECK(theme_colour_difference(held.fill, rest.fill) >= MIN_STATE_STEP);
                if (field) {
                    // Its fill steps from sunken, and its value and chevron read on it.
                    CHECK(theme_colour_difference(open.fill, rest.fill) >= MIN_STATE_STEP);
                    CHECK(theme_contrast_ratio(tokens.colour(colour_token::STRONG), open.fill) >= MIN_TEXT_CONTRAST);
                    CHECK(theme_contrast_ratio(tokens.colour(colour_token::MUTED), open.fill) >= MIN_TEXT_CONTRAST);
                    continue;
                }
                // The button's fill steps too, visibly, towards its light text, at least FILL_APART in three themes.
                const f64 fillApart = theme_colour_difference(open.fill, rest.fill);
                const theme_colour &text = tokens.colour(colour_token::BODY_TEXT);
                CHECK(fillApart >= MIN_STATE_STEP);
                CHECK(std::abs(fillApart - BUTTON_FILL_APART[themeIndex]) < 0.001);
                CHECK((fillApart >= FILL_APART) == (name == "Autumn" || name == "Aurora" || name == "High contrast"));
                CHECK(theme_contrast_ratio(text, open.fill) < theme_contrast_ratio(text, rest.fill));
                CHECK(theme_contrast_ratio(text, open.fill) >= MIN_TEXT_CONTRAST);
            }
        }
    }

    TEST_CASE("regression - phase5 polish an open FIELD dropdown is told from a focused closed one, fill and chevron") {
        // The polish the state looks' round deferred: an open FIELD dropdown (sunken inside an accent edge) looked
        // almost as a closed one with the keyboard's focus ring (sunken inside a 1 px accent ring). Open, it takes
        // GHOST_HOVERED and its chevron points up, as an open BUTTON dropdown's does; focused and closed, it keeps
        // sunken and its chevron points down.
        kit_test::kit_test_frame frame;
        const rect bounds = rect::at(math::vec2(100.0f, 100.0f), math::vec2(180.0f, 22.0f));
        const rect chevronArea{math::vec2(bounds.max.x - 6.0f - 10.0f - 1.0f, bounds.min.y), bounds.max};
        for (const std::string_view name : kit_test::builtin_theme_names()) {
            CAPTURE(name);
            frame.kit().apply_theme(kit_test::builtin(name));
            const token_set &tokens = frame.kit().tokens();
            const theme_colour muted = tokens.colour(colour_token::MUTED);
            const auto chevron_of = [&](item_state_flags look, bool open) {
                const ImDrawList &list = kit_test::window_draw_list(frame_in(frame, look, [&] {
                    const dropdown_props props = {.value = "World", .look = dropdown_look::FIELD, .open = open};
                    (void) dropdown("space", props, bounds);
                }));
                std::vector<math::vec2> points = {};
                const ImU32 packed = IM_COL32(muted.r, muted.g, muted.b, muted.a);
                for (const ImDrawVert &vertex : list.VtxBuffer) {
                    if (vertex.col == packed && chevronArea.contains(math::vec2(vertex.pos.x, vertex.pos.y))) {
                        points.emplace_back(vertex.pos.x, vertex.pos.y);
                    }
                }
                return points;
            };
            const std::vector<math::vec2> focused = chevron_of(item_state_flags::FOCUSED, false);
            const record_item focusedItem = recorded(frame, "space");
            const std::vector<math::vec2> open = chevron_of(item_state_flags::NONE, true);
            const record_item openItem = recorded(frame, "space");
            CHECK(focusedItem.fill == colour_token::SUNKEN);
            CHECK(openItem.fill == colour_token::GHOST_HOVERED);
            const f64 apart = theme_colour_difference(tokens.colour(openItem.fill), tokens.colour(focusedItem.fill));
            CHECK(apart >= MIN_STATE_STEP);
            // The open chevron is the closed one turned half way about its centre: down becomes up.
            REQUIRE_FALSE(focused.empty());
            REQUIRE(open.size() == focused.size());
            math::vec2 low = focused[0];
            math::vec2 high = focused[0];
            for (const math::vec2 &point : focused) {
                low = math::vec2(std::min(low.x, point.x), std::min(low.y, point.y));
                high = math::vec2(std::max(high.x, point.x), std::max(high.y, point.y));
            }
            const math::vec2 centre = (low + high) * 0.5f;
            const auto sorted = [](std::vector<math::vec2> points) {
                std::sort(points.begin(), points.end(), [](const math::vec2 &left, const math::vec2 &right) {
                    return left.x != right.x ? left.x < right.x : left.y < right.y;
                });
                return points;
            };
            std::vector<math::vec2> turned = {};
            for (const math::vec2 &point : focused) {
                turned.push_back(centre * 2.0f - point);
            }
            const std::vector<math::vec2> expected = sorted(turned);
            const std::vector<math::vec2> actual = sorted(open);
            // About the icon's square's centre, which the bounds of its ink lie within a fraction of a pixel of.
            for (usize index = 0; index < expected.size(); ++index) {
                CHECK(std::abs(expected[index].x - actual[index].x) < 0.25f);
                CHECK(std::abs(expected[index].y - actual[index].y) < 0.25f);
            }
            // And it points up: its tip (the ink furthest from its arms' ends) lies at the top.
            f32 openTop = open[0].y;
            for (const math::vec2 &point : open) {
                openTop = std::min(openTop, point.y);
            }
            CHECK(openTop == doctest::Approx(low.y).epsilon(0.05));
        }
    }

    TEST_CASE("regression - phase5 review an open or pressed FIELD dropdown's placeholder and mixed dash read") {
        // An open FIELD dropdown takes GHOST_HOVERED and a pressed one SUNKEN_HELD, fills faint was never derived on:
        // its placeholder and the mixed dash, faint, read 2.69:1 on Midnight's open fill. On a stepped fill they take
        // muted, at rest and under the pointer (sunken) they stay faint.
        kit_test::kit_test_frame frame;
        const rect bounds = rect::at(math::vec2(100.0f, 100.0f), math::vec2(180.0f, 22.0f));
        const rect textArea{bounds.min, math::vec2(bounds.max.x - 24.0f, bounds.max.y)};
        struct state {
            item_state_flags look = item_state_flags::NONE;
            bool open = false;
            colour_token fill = colour_token::SUNKEN;
            colour_token hint = colour_token::FAINT;
        };
        constexpr std::array<state, 4> STATES = {{
            {item_state_flags::NONE, false, colour_token::SUNKEN, colour_token::FAINT},
            {item_state_flags::HOVERED, false, colour_token::SUNKEN, colour_token::FAINT},
            {item_state_flags::NONE, true, colour_token::GHOST_HOVERED, colour_token::MUTED},
            {item_state_flags::HELD, false, colour_token::SUNKEN_HELD, colour_token::MUTED},
        }};
        for (const std::string_view name : kit_test::builtin_theme_names()) {
            CAPTURE(name);
            frame.kit().apply_theme(kit_test::builtin(name));
            const token_set &tokens = frame.kit().tokens();
            for (const state &entry : STATES) {
                CAPTURE(entry.open);
                CAPTURE(static_cast<u32>(entry.look));
                // A placeholder.
                (void) frame_in(frame, entry.look, [&] {
                    const dropdown_props props = {
                      .value = "Choose",
                      .look = dropdown_look::FIELD,
                      .open = entry.open,
                      .placeholder = true,
                    };
                    (void) dropdown("space", props, bounds);
                });
                const record_item placeholder = recorded(frame, "space");
                REQUIRE(placeholder.fill == entry.fill);
                CHECK(placeholder.text == entry.hint);
                const theme_colour &ink = tokens.colour(placeholder.text);
                const f64 reads = theme_contrast_ratio(ink, tokens.colour(placeholder.fill));
                CHECK(reads >= MIN_FAINT_CONTRAST);
                // The mixed dash, in the same colour.
                const ImDrawList &list = kit_test::window_draw_list(frame_in(frame, entry.look, [&] {
                    const dropdown_props props = {
                      .value = "World",
                      .look = dropdown_look::FIELD,
                      .open = entry.open,
                      .marks = field_mark_flags::MIXED,
                    };
                    (void) dropdown("space", props, bounds);
                }));
                const theme_colour dash = tokens.colour(entry.hint);
                const theme_colour other = tokens.colour(entry.hint == colour_token::FAINT ? colour_token::MUTED :
                  colour_token::FAINT);
                usize inHint = 0;
                usize inOther = 0;
                for (const ImDrawVert &vertex : list.VtxBuffer) {
                    if (!textArea.contains(math::vec2(vertex.pos.x, vertex.pos.y))) {
                        continue;
                    }
                    inHint += vertex.col == IM_COL32(dash.r, dash.g, dash.b, dash.a) ? 1 : 0;
                    inOther += vertex.col == IM_COL32(other.r, other.g, other.b, other.a) ? 1 : 0;
                }
                CHECK(inHint > 0);
                CHECK(inOther == 0);
            }
        }
    }

    TEST_CASE("controls - an interactive control without a key asserts") {
        kit_test::kit_test_frame frame;
        (void) frame.frame([] {
            CONJURE_CHECK_ASSERTS((void) button("", {.label = "No key"}));
            CONJURE_CHECK_ASSERTS((void) checkbox("", {}));
        });
    }

    TEST_CASE("controls - zero canary vertices and zero stock items, at rest, previewed and disabled "
      "[kit_conformance]") {
        kit_test::kit_test_frame frame;
        frame.kit().set_canary_enabled(true);
        (void) frame.frame([] {});
        kit_test::kit_probe_scope probe;
        const std::array<segment_item, 2> items = {{{{}, "2D"}, {{}, "3D"}}};
        for (const item_state_flags look : {item_state_flags::NONE, HOVERED, HELD, item_state_flags::FOCUSED}) {
            for (const bool disabled : {false, true}) {
                probe.reset();
                (void) frame.frame([&] {
                    const stock_canary_scope canary;
                    const disabled_scope off(disabled);
                    const state_preview_scope preview(look);
                    (void) button("button", {.label = "Pivot", .detail = "Local", .dropdown = true});
                    (void) button("dashed", {.label = "Add", .look = button_look::DASHED});
                    (void) icon_button("icon", {.icon = "tool.select"});
                    (void) toggle("toggle", {.icon = "play.pause", .emphasis = tone::PLAY, .on = true});
                    (void) segmented("segmented", {.items = items});
                    (void) checkbox("checkbox", {.label = "Grid", .checked = true});
                    (void) pin_toggle("pin", {.on = true});
                    badge({.text = "4"});
                    dot({});
                    label({.text = "Playing, paused"});
                    separator();
                    (void) dropdown("dropdown", {.value = "World", .look = dropdown_look::FIELD});
                });
                CHECK(frame.last_canary().vertices == 0);
                CHECK(kit_test::canary_vertices() == 0);
                CHECK(probe.stock_items() == 0);
                CHECK(probe.kit_items() > 0);
            }
        }
    }

    TEST_CASE("regression - controls-fields-5 controls fitted to their labels at a UI scale of 110 % draw them whole") {
        kit_test::kit_test_frame frame;
        const theme &midnight = kit_test::builtin("Midnight");
        const std::array<std::filesystem::path, 1> folders = {editor_test::bundled_font_folder()};
        // At 110 % the glyph advances are not dyadic, so the edges of a rectangle made for a text round its width.
        frame.kit().apply_theme(midnight, 1.1f);
        CONJURE_REQUIRE_OK(frame.kit().type().try_rebuild(midnight, 1.1f, folders));
        const ImFontGlyph *ellipsis = ellipsis_glyph(frame.kit().type().font(type_role::CONTROL));
        REQUIRE(ellipsis != nullptr);

        // The probe sees a cut: a label a pixel narrower than it measures ends in the ellipsis.
        const ImGuiWindow *cut = frame.frame([&] {
            const math::vec2 size = frame.kit().metrics().measure(type_role::CONTROL, "Pivot");
            const rect narrow = rect::at(math::vec2(100.0f, 100.0f), math::vec2(size.x - 1.0f, size.y));
            label({.text = "Pivot", .role = type_role::CONTROL}, narrow);
        });
        CHECK(glyph_quads(kit_test::window_draw_list(cut), *ellipsis) > 0);

        // Buttons, labelled toggles and labels at their measured sizes, from 128 px on (where a sum drops the
        // measured width's low bits), at whole and fractional starts: none is cut.
        constexpr std::array<std::string_view, 8> LABELS = {
          "Pivot", "Local", "Global", "Snap", "Layout", "Default", "Persist 4", "Move (W)",
        };
        constexpr u64 STARTS = 64;
        for (const std::string_view text : LABELS) {
            CAPTURE(text);
            // A frame per label keeps the draw list within its 16-bit indices.
            const ImGuiWindow *window = frame.frame([&] {
                for (u64 step = 0; step < STARTS; ++step) {
                    const id_scope ids(step);
                    const f32 x = 128.0f + static_cast<f32>(step) * 9.25f;
                    const f32 y = 10.0f + static_cast<f32>(step % 8) * 72.0f;
                    ImGui::SetCursorScreenPos(ImVec2(x, y));
                    (void) button("button", {.label = text});
                    ImGui::SetCursorScreenPos(ImVec2(x, y + 30.0f));
                    (void) toggle("toggle", {.label = text, .showLabel = true});
                    ImGui::SetCursorScreenPos(ImVec2(x, y + 60.0f));
                    label({.text = text, .role = type_role::CONTROL});
                }
            });
            CHECK(glyph_quads(kit_test::window_draw_list(window), *ellipsis) == 0);
        }
    }
}

// Phase 3's control looks (docs/design/04b_editor_widget_kit.md 3.16.4, 3.16.5): the pin's partial and covered looks
// the inspector's pins need, and a FIELD dropdown's field marks (the enum field's).

TEST_SUITE("editor/kit/controls") {
    TEST_CASE("pin_toggle - partial: the outline pin in persist, covered: on persistSoft, never stepped or pressed") {
        kit_test::kit_test_frame frame;
        const math::vec2 origin(310.0f, 40.0f);
        const rect partialAt = rect::at(origin, math::vec2(20.0f, 20.0f));
        const rect coveredAt = rect::at(origin + math::vec2(0.0f, 40.0f), math::vec2(20.0f, 20.0f));
        const std::function<void()> body = [&] {
            (void) pin_toggle("partial", {.label = "Pin all of it", .partial = true}, partialAt);
            (void) pin_toggle("covered", {.covered = true}, coveredAt);
        };
        const ImGuiWindow *window = frame.frame(body);
        CHECK(tokens_of(recorded(frame, "partial")) == tone_colours{colour_token::CLEAR, colour_token::CLEAR,
          colour_token::PERSIST});
        CHECK(tokens_of(recorded(frame, "covered")) == tone_colours{colour_token::PERSIST_SOFT, colour_token::CLEAR,
          colour_token::PERSIST});
        // Both draw the outline pin: no filled pin in persist where a pinned one would draw it.
        const ImDrawList &drawList = kit_test::window_draw_list(window);
        CHECK(kit_test::count_vertices(drawList, colour_of(frame, colour_token::PERSIST)) > 0);
        const ImGuiWindow *pinnedWindow = frame.frame([&] {
            (void) pin_toggle("pinned", {.on = true}, partialAt);
        });
        const usize filled = kit_test::count_vertices(kit_test::window_draw_list(pinnedWindow),
          colour_of(frame, colour_token::PERSIST));
        const ImGuiWindow *outlineWindow = frame.frame([&] {
            (void) pin_toggle("partial", {.partial = true}, partialAt);
        });
        const usize outline = kit_test::count_vertices(kit_test::window_draw_list(outlineWindow),
          colour_of(frame, colour_token::PERSIST));
        CHECK(outline != filled);

        // Partial steps as an off pin does, its icon still persist; covered never steps.
        (void) frame_in(frame, HOVERED, body);
        CHECK(recorded(frame, "partial").fill == colour_token::GHOST_HOVERED);
        CHECK(recorded(frame, "partial").text == colour_token::PERSIST);
        CHECK(recorded(frame, "covered").fill == colour_token::PERSIST_SOFT);
        (void) frame_in(frame, HELD, body);
        CHECK(recorded(frame, "partial").fill == colour_token::GHOST_HELD);
        CHECK(recorded(frame, "covered").fill == colour_token::PERSIST_SOFT);

        // Precedence: covered wins over on, on over partial.
        (void) frame.frame([&] {
            (void) pin_toggle("both", {.on = true, .covered = true}, partialAt);
            (void) pin_toggle("onPartial", {.on = true, .partial = true}, coveredAt);
        });
        CHECK(tokens_of(recorded(frame, "both")) == tone_colours{colour_token::PERSIST_SOFT, colour_token::CLEAR,
          colour_token::PERSIST});
        CHECK(recorded(frame, "onPartial").fill == colour_token::PERSIST_SOFT);

        // A press on a covered pin is nothing; on a partial one, a press.
        bool partialPressed = false;
        bool coveredPressed = false;
        const std::function<void()> pressable = [&] {
            (void) frame.frame([&] {
                partialPressed = pin_toggle("partial", {.partial = true}, partialAt) || partialPressed;
                coveredPressed = pin_toggle("covered", {.covered = true}, coveredAt) || coveredPressed;
            });
        };
        click(frame, partialAt.centre(), pressable);
        click(frame, coveredAt.centre(), pressable);
        CHECK(partialPressed);
        CHECK_FALSE(coveredPressed);

        // Disabled, covered keeps its plain filled look with the dimmed edge, as a pin that is on.
        (void) frame.frame([&] {
            const disabled_scope disabled(true);
            (void) pin_toggle("covered", {.covered = true}, coveredAt);
            (void) pin_toggle("partial", {.partial = true}, partialAt);
        });
        CHECK(tokens_of(recorded(frame, "covered")) == tone_colours{colour_token::CONTROL, colour_token::DISABLED_LINE,
          colour_token::DISABLED_TEXT});
        CHECK(tokens_of(recorded(frame, "partial")) == tone_colours{colour_token::CLEAR, colour_token::CLEAR,
          colour_token::DISABLED_TEXT});
    }

    TEST_CASE("pin_toggle - the persist icon reads on a partial pin's steps and a covered one's fill in every theme") {
        kit_test::kit_test_frame frame;
        for (const std::string_view name : kit_test::builtin_theme_names()) {
            CAPTURE(name);
            frame.kit().apply_theme(kit_test::builtin(name));
            const token_set &tokens = frame.kit().tokens();
            const theme_colour &persist = tokens.colour(colour_token::PERSIST);
            for (const colour_token fill : {colour_token::GHOST_HOVERED, colour_token::GHOST_HELD,
                   colour_token::PERSIST_SOFT}) {
                CAPTURE(to_string(fill));
                CHECK(theme_contrast_ratio(persist, tokens.colour(fill)) >= static_cast<f64>(MIN_ICON_CONTRAST));
            }
            // At rest a partial pin is clear: the icon on the surfaces a row lies on.
            for (const colour_token surface : {colour_token::PANEL, colour_token::HEAD}) {
                CAPTURE(to_string(surface));
                CHECK(theme_contrast_ratio(persist, tokens.colour(surface)) >= static_cast<f64>(MIN_ICON_CONTRAST));
            }
        }
    }

    TEST_CASE("dropdown - a FIELD dropdown's marks: persisted edge and ring, error, read-only, placeholder, mixed") {
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        const rect bounds = rect::at(math::vec2(106.0f, 60.0f), math::vec2(198.0f, 22.0f));
        dropdown_props props = {.value = "World", .look = dropdown_look::FIELD, .height = control_height::TINY};
        const auto draw = [&] {
            return frame.frame([&] {
                (void) dropdown("space", props, bounds);
            });
        };
        props.marks = field_mark_flags::PERSISTED;
        const ImGuiWindow *persisted = draw();
        CHECK(recorded(frame, "space").line == colour_token::PERSIST);
        const rect ring = kit_test::vertex_bounds(kit_test::window_draw_list(persisted),
          colour_of(frame, colour_token::PERSIST_SOFT));
        // Outside the field's edge, around it.
        CHECK(ring.min.x < bounds.min.x);
        CHECK(ring.min.y < bounds.min.y);
        CHECK(ring.max.x > bounds.max.x);
        CHECK(ring.max.y > bounds.max.y);
        // The 1 px ring just outside, its anti-aliased line's vertices a pixel further out.
        CHECK(kit_test::near(ring, bounds.inset(-2.0f), 0.5f));
        // Open, the accent edge wins over the persisted one.
        props.open = true;
        (void) draw();
        CHECK(recorded(frame, "space").line == colour_token::FOCUS_RING);
        props.open = false;
        props.marks = field_mark_flags::INVALID;
        (void) draw();
        CHECK(recorded(frame, "space").line == colour_token::ERR);
        props.marks = field_mark_flags::READ_ONLY;
        (void) draw();
        CHECK(recorded(frame, "space").fill == colour_token::CLEAR);
        CHECK(recorded(frame, "space").text == colour_token::MUTED);
        props.marks = field_mark_flags::NONE;
        props.placeholder = true;
        props.value = "None";
        (void) draw();
        CHECK(recorded(frame, "space").text == colour_token::FAINT);
        // Mixed: the dash where the value starts, the value recorded.
        props.placeholder = false;
        props.value = "World";
        props.marks = field_mark_flags::MIXED;
        const ImGuiWindow *mixed = draw();
        CHECK(frame.kit().record().text_of(recorded(frame, "space")) == "World");
        CHECK(kit_test::vertex_bounds(kit_test::window_draw_list(mixed), colour_of(frame, colour_token::FAINT)) ==
          rect{math::vec2(112.0f, 71.0f), math::vec2(122.0f, 72.0f)});
        // Disabled, every mark gives way to the disabled look.
        props.marks = field_mark_flags::PERSISTED | field_mark_flags::INVALID;
        (void) frame.frame([&] {
            const disabled_scope disabled(true);
            (void) dropdown("space", props, bounds);
        });
        CHECK(recorded(frame, "space").line == colour_token::DISABLED_LINE);
        CHECK(recorded(frame, "space").text == colour_token::DISABLED_TEXT);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("regression - phase3a props-2 a checkbox shows the field marks, persisted, invalid, read-only, mixed") {
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        const rect area = rect::at(math::vec2(30.0f, 30.0f), math::vec2(14.0f, 14.0f));
        field_mark_flags marks = field_mark_flags::NONE;
        bool checked = true;
        bool pressed = false;
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                pressed = pressed || checkbox("flip", {.checked = checked, .name = "Flip X", .marks = marks}, area);
            });
        };
        frame.set_mouse(math::vec2(500.0f, 500.0f), false);
        draw();
        // Without a label its name is recorded, never drawn.
        CHECK(frame.kit().record().text_of(recorded(frame, "flip")) == "Flip X");

        // PERSISTED: the persist edge on the accent fill, and the persistSoft ring outside the box.
        marks = field_mark_flags::PERSISTED;
        const ImGuiWindow *window = frame.frame([&] {
            (void) checkbox("flip", {.checked = checked, .marks = marks}, area);
        });
        CHECK(recorded(frame, "flip").fill == colour_token::ACCENT_FILL);
        CHECK(recorded(frame, "flip").line == colour_token::PERSIST);
        const ImDrawList &persisted = kit_test::window_draw_list(window);
        CHECK(kit_test::count_vertices(persisted, colour_of(frame, colour_token::PERSIST)) > 0);
        const rect ring = kit_test::vertex_bounds(persisted, colour_of(frame, colour_token::PERSIST_SOFT));
        CHECK(ring.min.x < area.min.x);
        CHECK(ring.max.x > area.max.x);
        // INVALID: the error edge, over the persist one.
        marks = field_mark_flags::INVALID | field_mark_flags::PERSISTED;
        draw();
        CHECK(recorded(frame, "flip").line == colour_token::ERR);
        // READ_ONLY: no fill, a muted tick, and a click never presses it.
        marks = field_mark_flags::READ_ONLY;
        draw();
        CHECK(recorded(frame, "flip").fill == colour_token::CLEAR);
        CHECK(recorded(frame, "flip").text == colour_token::MUTED);
        click(frame, area.centre(), draw);
        CHECK_FALSE(pressed);
        // MIXED: a clear box with a faint dash instead of the tick, centred; a click reports the press.
        marks = field_mark_flags::MIXED;
        frame.set_mouse(math::vec2(500.0f, 500.0f), false);
        draw();
        window = frame.frame([&] {
            (void) checkbox("flip", {.checked = checked, .marks = marks}, area);
        });
        CHECK(recorded(frame, "flip").fill == colour_token::SUNKEN);
        CHECK(recorded(frame, "flip").text == colour_token::FAINT);
        const ImDrawList &mixed = kit_test::window_draw_list(window);
        CHECK(kit_test::count_vertices(mixed, colour_of(frame, colour_token::ACCENT_FILL_TEXT)) == 0);
        const rect dash = kit_test::vertex_bounds(mixed, colour_of(frame, colour_token::FAINT));
        CHECK(dash.width() == doctest::Approx(10.0f));
        CHECK(dash.centre().x == doctest::Approx(area.centre().x));
        CHECK(dash.centre().y == doctest::Approx(area.centre().y).epsilon(0.05));
        click(frame, area.centre(), draw);
        CHECK(pressed);
        // Disabled: the dash dims with the box.
        pressed = false;
        frame.set_mouse(math::vec2(500.0f, 500.0f), false);
        (void) frame.frame([&] {
            const disabled_scope off;
            (void) checkbox("flip", {.checked = checked, .marks = marks}, area);
        });
        CHECK(recorded(frame, "flip").text == colour_token::DISABLED_TEXT);
        CHECK(recorded(frame, "flip").line == colour_token::DISABLED_LINE);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("checkbox - #470 one that stands for a group of which some is chosen is filled, with a dash") {
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        const rect area = rect::at(math::vec2(30.0f, 30.0f), math::vec2(14.0f, 14.0f));
        frame.set_mouse(math::vec2(500.0f, 500.0f), false);
        field_mark_flags marks = field_mark_flags::NONE;
        bool checked = false;
        bool disabled = false;
        const auto draw = [&]() -> const ImDrawList & {
            return kit_test::window_draw_list(frame.frame([&] {
                const disabled_scope off(disabled);
                (void) checkbox("pack", {.checked = checked, .marks = marks, .partly = true}, area);
            }));
        };
        SUBCASE("not all of it") {}
        SUBCASE("over a tick") {
            checked = true;
        }
        const ImDrawList &partly = draw();
        CHECK(recorded(frame, "pack").fill == colour_token::ACCENT_FILL);
        CHECK(recorded(frame, "pack").line == colour_token::ACCENT_FILL);
        CHECK(recorded(frame, "pack").text == colour_token::ACCENT_FILL_TEXT);
        const rect dash = kit_test::vertex_bounds(partly, colour_of(frame, colour_token::ACCENT_FILL_TEXT));
        CHECK(dash.width() == doctest::Approx(10.0f));
        CHECK(dash.height() < 3.0f);
        CHECK(dash.centre().y == doctest::Approx(area.centre().y).epsilon(0.05));
        // Values that differ are no choice: the mixed mark stays a clear box.
        marks = field_mark_flags::MIXED;
        (void) draw();
        CHECK(recorded(frame, "pack").fill == colour_token::SUNKEN);
        CHECK(recorded(frame, "pack").text == colour_token::FAINT);
        marks = field_mark_flags::NONE;
        disabled = true;
        (void) draw();
        CHECK(recorded(frame, "pack").fill == colour_token::CONTROL);
        CHECK(recorded(frame, "pack").text == colour_token::DISABLED_TEXT);
        frame.kit().set_metrics(nullptr);
    }
}

/*---------------------------------------------------------------------------*/
// Phase 4: progress, sparkline, the dashed look's states, a pin over a highlight band

namespace {
    /// <summary>
    /// The frame times of a sparkline sample: steady at 16.6 ms with a spike of 29.4 at index 22.
    /// </summary>
    [[nodiscard]] std::array<f32, 60> frame_times() noexcept {
        std::array<f32, 60> times = {};
        for (usize index = 0; index < times.size(); ++index) {
            times[index] = 16.6f;
        }
        times[22] = 29.4f;
        return times;
    }
}

TEST_SUITE("editor/kit/controls") {
    TEST_CASE("nav_row - fills its line at 26 px, clear at rest, the page shown on accentSoft, a press reports it") {
        const fixed_text_metrics metrics;
        const token_set tokens = make_token_set(kit_test::builtin("Midnight"));
        const nav_row_props page = {.label = "Themes"};
        CHECK(measure(page, metrics, tokens).x == doctest::Approx(10.0f + 6.0f * CELL + 10.0f));
        CHECK(measure(page, metrics, tokens).y == 26.0f);

        kit_test::kit_test_frame frame;
        frame.kit().set_metrics(&metrics);
        const rect place = rect::at(math::vec2(20.0f, 10.0f), math::vec2(188.0f, 26.0f));
        bool pressed = false;
        click(frame, math::vec2(150.0f, 20.0f), [&] {
            (void) frame.frame([&] {
                pressed = nav_row("themes", page, place) || pressed;
                (void) nav_row("graphics", {.label = "Graphics", .selected = true},
                  rect::at(math::vec2(20.0f, 36.0f), math::vec2(188.0f, 26.0f)));
            });
        });
        CHECK(pressed);
        frame.set_mouse(math::vec2(700.0f, 500.0f), false);
        for (int count = 0; count < 2; ++count) {
            (void) frame.frame([&] {
                (void) nav_row("themes", page);
                (void) nav_row("graphics", {.label = "Graphics", .selected = true});
            });
        }
        const record_item &rest = recorded(frame, "themes");
        CHECK(rest.kind == widget_kind::NAV_ROW);
        CHECK(rest.fill == colour_token::CLEAR);
        CHECK(rest.text == colour_token::BODY_TEXT);
        CHECK(rest.bounds.height() == 26.0f);
        CHECK(rest.bounds.width() > measure(page, metrics, tokens).x);
        CHECK(frame.kit().record().text_of(rest) == "Themes");
        const record_item &shown = recorded(frame, "graphics");
        CHECK(shown.fill == colour_token::ACCENT_SOFT);
        CHECK(shown.text == colour_token::ACCENT_TEXT);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("choice_card - 138 px wide around its picture, an accent edge when chosen, a press reports it") {
        const fixed_text_metrics metrics;
        const token_set tokens = make_token_set(kit_test::builtin("Midnight"));
        const choice_card_props card = {.label = "Origin"};
        const math::vec2 size = measure(card, metrics, tokens);
        CHECK(size.x == 138.0f);
        // 7 + the name's 16 + 6 + the picture (124 wide, as tall as 136 x 86 makes it) + 7.
        CHECK(size.y == std::round(36.0f + 124.0f * 86.0f / 136.0f));
        const rect place = rect::at(math::vec2(20.0f, 10.0f), size);
        const rect picture = choice_card_picture(place, tokens);
        CHECK(picture.min == math::vec2(27.0f, 39.0f));
        CHECK(picture.max == math::vec2(151.0f, 10.0f + size.y - 7.0f));

        kit_test::kit_test_frame frame;
        frame.kit().set_metrics(&metrics);
        bool pressed = false;
        click(frame, picture.centre(), [&] {
            (void) frame.frame([&] {
                pressed = choice_card("origin", card, place) || pressed;
            });
        });
        CHECK(pressed);
        frame.set_mouse(math::vec2(700.0f, 500.0f), false);
        for (int count = 0; count < 2; ++count) {
            (void) frame.frame([&] {
                (void) choice_card("origin", card, place);
                (void) choice_card("chosen", {.label = "Intersect", .selected = true},
                  rect::at(math::vec2(200.0f, 10.0f), size));
            });
        }
        CHECK(recorded(frame, "origin").kind == widget_kind::CHOICE_CARD);
        CHECK(recorded(frame, "origin").line == colour_token::CONTROL_LINE);
        CHECK(recorded(frame, "chosen").line == colour_token::ACCENT);
        CHECK(recorded(frame, "chosen").text == colour_token::STRONG);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("choice_card - its name is centred over the picture") {
        kit_test::kit_test_frame frame;
        const std::array<std::filesystem::path, 1> folders = {editor_test::bundled_font_folder()};
        const theme &midnight = kit_test::builtin("Midnight");
        frame.kit().apply_theme(midnight);
        CONJURE_REQUIRE_OK(frame.kit().type().try_rebuild(midnight, 1.0f, folders));
        const rect place = rect::at(math::vec2(20.0f, 10.0f), math::vec2(138.0f, 114.0f));
        const ImGuiWindow *window = nullptr;
        for (int count = 0; count < 2; ++count) {
            window = frame.frame([&] {
                (void) choice_card("origin", {.label = "Origin", .selected = true}, place);
            });
        }
        const rect name = kit_test::vertex_bounds(
          kit_test::window_draw_list(window),
          colour_of(frame, colour_token::STRONG)
        );
        CHECK(name.width() > 20.0f);
        CHECK(name.width() < 60.0f);
        // The letters keep a different room of their own at each side.
        CHECK(std::abs(name.centre().x - place.centre().x) <= 1.5f);
    }

    TEST_CASE("arrange_progress - the track, the part done, the label at the end, a sweep without a fraction") {
        const token_set tokens = make_token_set(kit_test::builtin("Midnight"));
        const fixed_text_metrics metrics;
        const rect bounds = rect::at(math::vec2(10.0f, 20.0f), math::vec2(300.0f, 22.0f));
        CHECK(measure(progress_props{.width = 120.0f}, metrics, tokens) == math::vec2(120.0f, 22.0f));
        // Without a label the track takes the whole width; the part done its share, whole pixels, from the left.
        progress_parts parts = arrange_progress({.fraction = 0.42f}, bounds, 0.0, metrics, tokens);
        CHECK(parts.track == bounds);
        CHECK(parts.label.empty());
        CHECK(parts.done == rect{bounds.min, math::vec2(10.0f + 126.0f, 42.0f)});
        // A label keeps its width at the end, GAP_ROW after the track ("42 %" is four cells of BODY).
        parts = arrange_progress({.fraction = 1.0f, .label = "42 %"}, bounds, 0.0, metrics, tokens);
        const f32 label = 4.0f * CELL;
        CHECK(parts.label == rect{math::vec2(310.0f - label, 20.0f), bounds.max});
        CHECK(parts.track.max.x == 310.0f - label - 6.0f);
        CHECK(parts.done.min == parts.track.min);
        CHECK(parts.done.width() == std::round(parts.track.width()));
        // A fraction past 0 to 1 is held there; one that is no number counts as 0.
        CHECK(arrange_progress({.fraction = 2.0f}, bounds, 0.0, metrics, tokens).done == bounds);
        CHECK(arrange_progress({.fraction = -1.0f}, bounds, 0.0, metrics, tokens).done.width() == 0.0f);
        const f32 nan = std::numeric_limits<f32>::quiet_NaN();
        CHECK(arrange_progress({.fraction = nan}, bounds, 0.0, metrics, tokens).done.width() == 0.0f);
        // Indeterminate: a segment of PROGRESS_SEGMENT_SHARE sweeps from the left (at 0 s) to the right (one sweep
        // later) and back (two sweeps later); a time that is no number counts as 0.
        const f32 segment = std::round(300.0f * PROGRESS_SEGMENT_SHARE);
        const f64 sweep = static_cast<f64>(PROGRESS_SWEEP_SECONDS);
        const progress_parts start = arrange_progress({}, bounds, 0.0, metrics, tokens);
        CHECK(start.done == rect{bounds.min, math::vec2(10.0f + segment, 42.0f)});
        CHECK(arrange_progress({}, bounds, sweep, metrics, tokens).done.max.x == bounds.max.x);
        CHECK(arrange_progress({}, bounds, sweep * 0.5, metrics, tokens).done.min.x ==
          10.0f + (300.0f - segment) * 0.5f);
        CHECK(arrange_progress({}, bounds, sweep * 2.0, metrics, tokens).done == start.done);
        const f64 infinite = std::numeric_limits<f64>::infinity();
        CHECK(arrange_progress({}, bounds, infinite, metrics, tokens).done == start.done);
        // A label wider than the bounds leaves the track nothing, never an inverted one.
        const rect narrow = rect::at(math::vec2(0.0f), math::vec2(10.0f, 22.0f));
        const progress_parts squeezed = arrange_progress({.fraction = 0.5f, .label = "a long label"}, narrow, 0.0,
          metrics, tokens);
        CHECK(squeezed.track.width() == 0.0f);
        CHECK(squeezed.done.width() == 0.0f);
    }

    TEST_CASE("progress - a sunken track, the accent done, the label muted, disabled dimmed, passive and recorded") {
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        const rect bounds = rect::at(math::vec2(20.0f, 30.0f), math::vec2(300.0f, 22.0f));
        bool disabled = false;
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                const disabled_scope off(disabled);
                progress({.fraction = 0.5f, .label = "50 %"}, bounds);
            });
        };
        frame.set_mouse(bounds.centre(), false);
        draw();
        const ImGuiWindow *window = frame.frame([&] {
            progress({.fraction = 0.5f, .label = "50 %"}, bounds);
        });
        const record_item *item = nullptr;
        for (const record_item &recordedItem : frame.kit().record().items()) {
            if (recordedItem.kind == widget_kind::PROGRESS) {
                item = &recordedItem;
            }
        }
        REQUIRE(item != nullptr);
        CHECK(frame.kit().record().text_of(*item) == "50 %");
        CHECK(item->bounds == bounds);
        CHECK(tokens_of(*item) == tone_colours{colour_token::SUNKEN, colour_token::CONTROL_LINE, colour_token::ACCENT});
        // Passive: the pointer over it hovers nothing.
        CHECK_FALSE(item->has(item_state_flags::HOVERED));
        CHECK_FALSE(item->has(item_state_flags::INTERACTIVE));
        const ImDrawList &list = kit_test::window_draw_list(window);
        const rect done = kit_test::vertex_bounds(list, colour_of(frame, colour_token::ACCENT));
        const progress_parts parts = arrange_progress({.fraction = 0.5f, .label = "50 %"}, bounds, 0.0, metrics,
          frame.kit().tokens());
        CHECK(kit_test::near(done, parts.done));
        CHECK(kit_test::count_vertices(list, colour_of(frame, colour_token::MUTED)) == 0);   // no fonts: no glyphs
        disabled = true;
        draw();
        for (const record_item &recordedItem : frame.kit().record().items()) {
            if (recordedItem.kind == widget_kind::PROGRESS) {
                CHECK(tokens_of(recordedItem) == tone_colours{colour_token::CONTROL, colour_token::DISABLED_LINE,
                  colour_token::DISABLED_TEXT});
            }
        }
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("sparkline_range and sparkline_points - the given range or the values', one point a value or a column") {
        const std::array<f32, 60> times = frame_times();
        sparkline_props props = {.values = times, .minimum = 0.0f, .maximum = 33.3f};
        CHECK(sparkline_range(props) == math::vec2(0.0f, 33.3f));
        // No range given (or none that is one): the values' own, a flat line centred in a unit.
        props.maximum = 0.0f;
        CHECK(sparkline_range(props) == math::vec2(16.6f, 29.4f));
        const std::array<f32, 3> flat = {2.0f, 2.0f, 2.0f};
        CHECK(sparkline_range({.values = flat}) == math::vec2(1.5f, 2.5f));
        const f32 nan = std::numeric_limits<f32>::quiet_NaN();
        const std::array<f32, 2> none = {nan, std::numeric_limits<f32>::infinity()};
        CHECK(sparkline_range({.values = none}) == math::vec2(-0.5f, 0.5f));
        CHECK(sparkline_range({.values = times, .minimum = nan, .maximum = 10.0f}) == math::vec2(16.6f, 29.4f));

        // One point a value, the first at the left, the last at the right, held to the range; NaN at the bottom.
        const rect area = rect::at(math::vec2(10.0f, 10.0f), math::vec2(200.0f, 50.0f));
        std::array<math::vec2, MAX_SPARKLINE_POINTS> points = {};
        const std::array<f32, 4> four = {0.0f, 10.0f, 20.0f, nan};
        const sparkline_props small = {.values = four, .minimum = 0.0f, .maximum = 10.0f};
        CHECK(sparkline_points(small, area, points) == 4);
        CHECK(points[0] == math::vec2(10.0f, 60.0f));
        CHECK(points[1].y == 10.0f);
        CHECK(points[2].y == 10.0f);
        CHECK(points[3] == math::vec2(210.0f, 60.0f));
        CHECK(points[1].x == doctest::Approx(10.0f + 200.0f / 3.0f));
        // A single value lies in the middle.
        const std::array<f32, 1> one = {5.0f};
        CHECK(sparkline_points({.values = one, .minimum = 0.0f, .maximum = 10.0f}, area, points) == 1);
        CHECK(points[0] == math::vec2(110.0f, 35.0f));
        // More values than pixel columns: one point a column, the largest of its samples, so a spike stays.
        std::vector<f32> many(1000, 1.0f);
        many[517] = 9.0f;
        const sparkline_props dense = {.values = many, .minimum = 0.0f, .maximum = 10.0f};
        const usize shown = sparkline_points(dense, area, points);
        CHECK(shown == 200);
        usize spikes = 0;
        for (usize index = 0; index < shown; ++index) {
            spikes += points[index].y < 20.0f ? 1u : 0u;
        }
        CHECK(spikes == 1);
        // And the room given: fewer points than values, the spike still among them.
        std::array<math::vec2, 8> few = {};
        CHECK(sparkline_points(dense, area, few) == 8);
        CHECK(std::any_of(few.begin(), few.end(), [](const math::vec2 &point) {
            return point.y < 20.0f;
        }));
        // Nothing without values, room or area.
        CHECK(sparkline_points({}, area, points) == 0);
        CHECK(sparkline_points(small, rect{}, points) == 0);
        // The sample at an x: the nearest point's, or the largest of a column's; none outside the area.
        CHECK(sparkline_sample_at(small, area, 10.0f) == 0u);
        CHECK(sparkline_sample_at(small, area, 210.0f) == 3u);
        CHECK(sparkline_sample_at(small, area, 80.0f) == 1u);
        CHECK_FALSE(sparkline_sample_at(small, area, 9.0f).has_value());
        CHECK_FALSE(sparkline_sample_at(small, area, nan).has_value());
        CHECK_FALSE(sparkline_sample_at({}, area, 50.0f).has_value());
        const f32 spikeX = 10.0f + 200.0f * 517.0f / 1000.0f;
        CHECK(sparkline_sample_at(dense, area, spikeX) == 517u);
    }

    TEST_CASE("sparkline - its line in the colour on a sunken box, the hovered sample's dot and value, no allocation") {
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        const std::array<f32, 60> times = frame_times();
        const rect bounds = rect::at(math::vec2(20.0f, 30.0f), math::vec2(340.0f, 80.0f));
        bool disabled = false;
        const sparkline_props props = {
          .values = times,
          .minimum = 0.0f,
          .maximum = 33.3f,
          .label = "frame ms",
          .unit = "ms",
        };
        const ImGuiWindow *window = nullptr;
        const std::function<void()> draw = [&] {
            window = frame.frame([&] {
                const disabled_scope off(disabled);
                sparkline("frames", props, bounds);
            });
        };
        frame.set_mouse(math::vec2(600.0f, 500.0f), false);
        draw();
        draw();
        const record_item &item = recorded(frame, "frames");
        CHECK(item.kind == widget_kind::SPARKLINE);
        CHECK(frame.kit().record().text_of(item) == "frame ms");
        CHECK(item.bounds == bounds);
        CHECK(tokens_of(item) == tone_colours{colour_token::SUNKEN, colour_token::CONTROL_LINE, colour_token::ACCENT});
        // The line spans the box less PAD_FIELD; its highest point is the spike.
        const theme_colour accent = colour_of(frame, colour_token::ACCENT);
        const rect line = kit_test::vertex_bounds(kit_test::window_draw_list(window), accent);
        CHECK(line.min.x >= bounds.min.x + 5.0f);
        CHECK(line.max.x <= bounds.max.x - 5.0f);
        const f32 spikeY = bounds.max.y - 6.0f - (29.4f / 33.3f) * 68.0f;
        CHECK(line.min.y == doctest::Approx(spikeY).epsilon(0.03));
        // Steady frames allocate nothing.
        CONJURE_CHECK_NO_ALLOCATIONS(draw());
        // The pointer over the spike: a dot there and its value in a tooltip.
        const rect area{bounds.min + math::vec2(6.0f), bounds.max - math::vec2(6.0f)};
        const f32 spikeX = std::floor(area.min.x + area.width() * 22.0f / 59.0f);
        frame.set_mouse(math::vec2(spikeX, bounds.centre().y), false);
        for (i32 index = 0; index < 40; ++index) {
            draw();
        }
        CHECK(recorded(frame, "frames").has(item_state_flags::HOVERED));
        bool tipped = false;
        for (const record_item &recordedItem : frame.kit().record().items()) {
            tipped = tipped || frame.kit().record().text_of(recordedItem) == "29.40 ms";
        }
        CHECK(tipped);
        // Disabled: the line in DISABLED_TEXT, the edge dimmed.
        disabled = true;
        draw();
        CHECK(tokens_of(recorded(frame, "frames")) == tone_colours{colour_token::SUNKEN, colour_token::DISABLED_LINE,
          colour_token::DISABLED_TEXT});
        CHECK(kit_test::count_vertices(kit_test::window_draw_list(window), accent) == 0);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("button - DASHED: an unfilled dashed outline, a ghost's steps inside it under the pointer and pressed") {
        kit_test::kit_test_frame frame;
        const rect bounds = rect::at(math::vec2(20.0f, 20.0f), math::vec2(300.0f, 28.0f));
        const button_props add = {
          .label = "Add component",
          .icon = "action.add",
          .look = button_look::DASHED,
          .height = control_height::LARGE,
          .iconSize = metric::ICON_SMALL,
        };
        for (const std::string_view name : kit_test::builtin_theme_names()) {
            CAPTURE(name);
            frame.kit().apply_theme(kit_test::builtin(name));
            (void) frame.frame([&] {
                (void) button("rest", add, bounds);
                {
                    const state_preview_scope preview(HOVERED);
                    (void) button("hovered", add, rect::at(math::vec2(20.0f, 60.0f), bounds.size()));
                }
                {
                    const state_preview_scope preview(HELD);
                    (void) button("held", add, rect::at(math::vec2(20.0f, 100.0f), bounds.size()));
                }
            });
            CHECK(tokens_of(recorded(frame, "rest")) == tone_colours{colour_token::CLEAR, colour_token::CONTROL_LINE,
              colour_token::BODY_TEXT});
            CHECK(recorded(frame, "hovered").fill == colour_token::GHOST_HOVERED);
            CHECK(recorded(frame, "held").fill == colour_token::GHOST_HELD);
            CHECK(recorded(frame, "held").line == colour_token::CONTROL_LINE);
        }
        frame.kit().apply_theme(kit_test::builtin("Midnight"));
    }

    TEST_CASE("pin_toggle - over a highlight band its faint outline takes muted, which reads there, the rest kept") {
        kit_test::kit_test_frame frame;
        (void) frame.frame([] {
            (void) pin_toggle("plain", {.label = "Pin"});
            (void) pin_toggle("lit", {.label = "Pin", .highlighted = true});
            (void) pin_toggle("lit_on", {.label = "Pin", .on = true, .highlighted = true});
            (void) pin_toggle("lit_partial", {.label = "Pin", .partial = true, .highlighted = true});
        });
        CHECK(recorded(frame, "plain").text == colour_token::FAINT);
        CHECK(recorded(frame, "lit").text == colour_token::MUTED);
        CHECK(recorded(frame, "lit_on").text == colour_token::PERSIST);
        CHECK(recorded(frame, "lit_partial").text == colour_token::PERSIST);
        // Muted reads on the band (persistSoft) as an icon in every built-in, where faint falls to 2.4:1.
        for (const std::string_view name : kit_test::builtin_theme_names()) {
            CAPTURE(name);
            const token_set tokens = make_token_set(kit_test::builtin(name));
            const theme_colour band = tokens.colour(colour_token::PERSIST_SOFT);
            CHECK(theme_contrast_ratio(tokens.colour(colour_token::MUTED), band) >= MIN_ICON_CONTRAST);
            CHECK(theme_contrast_ratio(tokens.colour(colour_token::BODY_TEXT), band) >= MIN_TEXT_CONTRAST);
        }
    }
}
