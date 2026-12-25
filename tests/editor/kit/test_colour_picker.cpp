#include "conjure/testing/doctest.h"

#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/assert_capture.h"

#include "kit/support/kit_test_support.h"

#include "conjure/core/math.h"
#include "conjure/core/types.h"
#include "conjure/editor/kit/colour_picker.h"
#include "conjure/editor/kit/fields.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/layout.h"
#include "conjure/editor/kit/paint.h"
#include "conjure/editor/kit/popups.h"
#include "conjure/editor/kit/record.h"
#include "conjure/editor/kit/tokens.h"
#include "conjure/editor/kit/widget.h"
#include "conjure/editor/theme.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <functional>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// colour_picker.h (docs/design/04b_editor_widget_kit.md 3.16.4, phase 4): the colour model, the colour picker (its
// area, strips, chips, hex and channels, one edit per drag, Escape putting a drag back, HDR colours keeping their
// intensity) and the gradient stop editor (select, move, add, remove, nudge), with no stock ImGui.

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::kit;

namespace {
    constexpr std::array<f32, 2> SCALES = {1.0f, 1.5f};

    // Where the pickers of these tests are drawn: their top left corner.
    constexpr math::vec2 ORIGIN = math::vec2(10.0f, 10.0f);

    /// <summary>
    /// The edit_results of a widget summed over frames.
    /// </summary>
    struct edit_log {
        u32 started = 0;
        u32 changed = 0;
        u32 committed = 0;
        u32 cancelled = 0;

        void add(const edit_result &result) noexcept {
            started += result.started ? 1 : 0;
            changed += result.changed ? 1 : 0;
            committed += result.committed ? 1 : 0;
            cancelled += result.cancelled ? 1 : 0;
        }
    };

    void enable_keyboard() {
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    }

    [[nodiscard]] const record_item &recorded(kit_test::kit_test_frame &frame, std::string_view key) {
        const record_item *item = frame.kit().record().find(key);
        REQUIRE(item != nullptr);
        return *item;
    }

    /// <summary>
    /// Hovers 'point' for two frames (so ImGui knows the window), then presses the left button there; it stays down.
    /// </summary>
    void press(kit_test::kit_test_frame &frame, const math::vec2 &point, const std::function<void()> &draw) {
        frame.set_mouse(point, false);
        draw();
        draw();
        frame.set_mouse(point, true);
        draw();
    }

    void release(kit_test::kit_test_frame &frame, const math::vec2 &point, const std::function<void()> &draw) {
        frame.set_mouse(point, false);
        draw();
    }

    void click(kit_test::kit_test_frame &frame, const math::vec2 &point, const std::function<void()> &draw) {
        press(frame, point, draw);
        release(frame, point, draw);
        draw();
    }

    void tap(ImGuiKey which, const std::function<void()> &draw) {
        kit_test::key(which, true);
        draw();
        kit_test::key(which, false);
        draw();
    }

    /// <summary>
    /// Types 'text' into the field of 'id' over its selected text and presses Enter (a keyboard edit, as Enter asks
    /// for one on the focused item).
    /// </summary>
    void enter_text(u32 id, const char *text, const std::function<void()> &draw) {
        ImGui::ActivateItemByID(id);
        ImGui::GetCurrentContext()->NavNextActivateFlags = ImGuiActivateFlags_PreferInput;
        draw();
        draw();
        kit_test::type_text(text);
        draw();
        tap(ImGuiKey_Enter, draw);
    }

    /// <summary>
    /// The whole pixel at a share of a rectangle across and down, as ImGui sees the pointer there (it floors the mouse
    /// position). A share of 1 lies on its far edge, outside it: ImGui's hover takes the near edges, not the far ones.
    /// </summary>
    [[nodiscard]] math::vec2 at_share(const rect &area, f32 across, f32 down) noexcept {
        return math::vec2(
          std::floor(area.min.x + area.width() * across),
          std::floor(area.min.y + area.height() * down)
        );
    }

    /// <summary>
    /// Where the area's handle centre travels at 100 %, the rectangle the picker reads the pointer on: the area inset
    /// by the handle's outer radius (half of PICKER_HANDLE and the LINE_WIDTH ring around it: 7), so the handle stays
    /// inside the area at every saturation and value.
    /// </summary>
    [[nodiscard]] rect handle_travel_at_100(const rect &area) noexcept {
        return area.inset(7.0f, 7.0f);
    }

    /// <summary>
    /// The share of a rectangle a point lies at, across and down, as the picker reads the pointer.
    /// </summary>
    [[nodiscard]] math::vec2 share_at(const rect &area, const math::vec2 &point) noexcept {
        return math::vec2(
          std::clamp((point.x - area.min.x) / area.width(), 0.0f, 1.0f),
          std::clamp((point.y - area.min.y) / area.height(), 0.0f, 1.0f)
        );
    }

    /// <summary>
    /// Presses at 'from', drags to 'to' (held) and releases there.
    /// </summary>
    void drag(
      kit_test::kit_test_frame &frame,
      const math::vec2 &from,
      const math::vec2 &to,
      const std::function<void()> &draw
    ) {
        press(frame, from, draw);
        frame.set_mouse(to, true);
        draw();
        release(frame, to, draw);
        draw();
    }

    [[nodiscard]] u8 byte_of(f32 share) noexcept {
        return static_cast<u8>(std::lround(std::clamp(share, 0.0f, 1.0f) * 255.0f));
    }

    /// <summary>
    /// The 8-bit colour of a hue, saturation and value, as the picker writes it.
    /// </summary>
    [[nodiscard]] theme_colour colour_of_hsv(const hsv_colour &hsv, u8 alpha) noexcept {
        const math::vec3 rgb = to_rgb(hsv);
        return theme_colour{byte_of(rgb.x), byte_of(rgb.y), byte_of(rgb.z), alpha};
    }

    // Where the gradient editors of the regression tests are drawn: 340 wide, the bar 15 to 345.
    const rect GRADIENT_BOUNDS = rect::at(math::vec2(10.0f, 20.0f), math::vec2(340.0f, 61.0f));

    /// <summary>
    /// The last frame's handle of the stop 'index' (the index-th GRADIENT_STOP item recorded).
    /// </summary>
    [[nodiscard]] record_item handle_item(kit_test::kit_test_frame &frame, usize index) {
        usize seen = 0;
        for (const record_item &item : frame.kit().record().items()) {
            if (item.kind == widget_kind::GRADIENT_STOP && seen++ == index) {
                return item;
            }
        }
        FAIL("no such gradient handle");
        return {};
    }

    /// <summary>
    /// Gives the keyboard to the handle of stop 'index' as a click on it does (it selects the stop too; a click at a
    /// handle's centre moves nothing), then takes the pointer far right of the editor and shows ImGui's keyboard
    /// cursor, as the arrows would.
    /// </summary>
    void focus_handle(kit_test::kit_test_frame &frame, usize index, const std::function<void()> &draw) {
        click(frame, handle_item(frame, index).bounds.centre(), draw);
        frame.set_mouse(math::vec2(600.0f, 500.0f), false);
        draw();
        ImGui::GetCurrentContext()->NavCursorVisible = true;
        draw();
    }

    [[nodiscard]] colour_picker_parts parts_at_100(bool alpha, bool before, bool hex) {
        static const token_set TOKENS = make_token_set(kit_test::builtin("Midnight"));
        return arrange_colour_picker(ORIGIN, alpha, before, hex, TOKENS);
    }
}

TEST_SUITE("editor/kit/colour_picker") {
    /*=======================================================================*/
    // Colour model

    TEST_CASE("hsv - the primaries, secondaries, greys and black, a hue of 1 is red, values held to 0 to 1") {
        CHECK(to_hsv(1.0f, 0.0f, 0.0f) == hsv_colour{0.0f, 1.0f, 1.0f});
        CHECK(to_hsv(0.0f, 1.0f, 0.0f).h == doctest::Approx(1.0f / 3.0f));
        CHECK(to_hsv(0.0f, 0.0f, 1.0f).h == doctest::Approx(2.0f / 3.0f));
        CHECK(to_hsv(1.0f, 1.0f, 0.0f).h == doctest::Approx(1.0f / 6.0f));
        CHECK(to_hsv(1.0f, 0.0f, 1.0f).h == doctest::Approx(5.0f / 6.0f));
        // A grey has no hue and no saturation; black no saturation either.
        CHECK(to_hsv(0.5f, 0.5f, 0.5f) == hsv_colour{0.0f, 0.0f, 0.5f});
        CHECK(to_hsv(0.0f, 0.0f, 0.0f) == hsv_colour{0.0f, 0.0f, 0.0f});
        // Out of range and not a number: held to 0 to 1, a NaN as 0.
        const f32 nan = std::numeric_limits<f32>::quiet_NaN();
        CHECK(to_hsv(2.0f, -1.0f, nan) == hsv_colour{0.0f, 1.0f, 1.0f});
        CHECK(to_rgb(hsv_colour{0.0f, 1.0f, 1.0f}) == math::vec3(1.0f, 0.0f, 0.0f));
        CHECK(to_rgb(hsv_colour{1.0f, 1.0f, 1.0f}) == math::vec3(1.0f, 0.0f, 0.0f));
        CHECK(to_rgb(hsv_colour{0.5f, 0.0f, 0.25f}) == math::vec3(0.25f, 0.25f, 0.25f));
        CHECK(to_rgb(hsv_colour{2.0f, nan, -1.0f}) == math::vec3(0.0f, 0.0f, 0.0f));
    }

    TEST_CASE("hsv - every colour of a grid of 8-bit colours comes back from its hue, saturation and value") {
        for (u32 r = 0; r <= 255; r += 17) {
            for (u32 g = 0; g <= 255; g += 17) {
                for (u32 b = 0; b <= 255; b += 17) {
                    const hsv_colour hsv = to_hsv(
                      static_cast<f32>(r) / 255.0f,
                      static_cast<f32>(g) / 255.0f,
                      static_cast<f32>(b) / 255.0f
                    );
                    const theme_colour back = colour_of_hsv(hsv, 255);
                    CHECK(back == theme_colour{static_cast<u8>(r), static_cast<u8>(g), static_cast<u8>(b), 255});
                }
            }
        }
    }

    /*=======================================================================*/
    // Colour picker: layout

    TEST_CASE("arrange_colour_picker - four channels wide, its parts GAP_ROW apart, each only when asked for") {
        const colour_picker_parts all = parts_at_100(true, true, true);
        // As wide as four channels (63: a vector component's 15 px tag and 48 px field) GAP_VECTOR apart.
        // editor UX round 2, item 14g: the channels abut (GAP_VECTOR 0), so the picker is 4 x 63 = 252 (was 267).
        CHECK(all.area == rect::at(ORIGIN, math::vec2(252.0f, 150.0f)));
        CHECK(all.hue == rect::at(math::vec2(10.0f, 166.0f), math::vec2(252.0f, 12.0f)));
        CHECK(all.alpha == rect::at(math::vec2(10.0f, 184.0f), math::vec2(252.0f, 12.0f)));
        // The before and now chips joined, then the hex to the right edge.
        CHECK(all.before == rect::at(math::vec2(10.0f, 202.0f), math::vec2(28.0f, 22.0f)));
        CHECK(all.now == rect::at(math::vec2(38.0f, 202.0f), math::vec2(28.0f, 22.0f)));
        // editor UX round 2, item 14g: 252 px wide.
        CHECK(all.hex == rect{math::vec2(72.0f, 202.0f), math::vec2(262.0f, 224.0f)});
        CHECK(all.channels == rect::at(math::vec2(10.0f, 230.0f), math::vec2(252.0f, 22.0f)));
        CHECK(all.size == math::vec2(252.0f, 242.0f));
        // Each channel is a component of a vector field of four across that width: a 15 px tag and a 48 px field.
        const row_arrangement channels = arrange_vector(4, all.channels, make_token_set(kit_test::builtin("Midnight")));
        CHECK(channels.box(0) == slot_box{10.0f, 15.0f});
        CHECK(channels.box(1) == slot_box{25.0f, 48.0f});
        // editor UX round 2, item 14g: the fourth channel's field starts 3 x 63 + 15 in, the channels abutting.
        CHECK(channels.box(7) == slot_box{214.0f, 48.0f});
        // Without alpha the chips and channels move up a strip; without a before the now chip leads; without hex
        // (an HDR colour) the row holds the chips alone.
        const colour_picker_parts plain = parts_at_100(false, false, false);
        CHECK(plain.alpha.empty());
        CHECK(plain.before.empty());
        CHECK(plain.hex.empty());
        CHECK(plain.now == rect::at(math::vec2(10.0f, 184.0f), math::vec2(28.0f, 22.0f)));
        CHECK(plain.channels.min.y == 212.0f);
        CHECK(plain.size == math::vec2(252.0f, 224.0f));     // editor UX round 2, item 14g: 252 px wide
        // At 150 % every size scales.
        const token_set large = make_token_set(kit_test::builtin("Midnight"), 1.5f);
        const colour_picker_parts scaled = arrange_colour_picker(math::vec2(0.0f), true, true, true, large);
        // editor UX round 2, item 14g: four channels abutting (GAP_VECTOR 0 at every scale).
        CHECK(scaled.area.width() == 95.0f * 4.0f);
        CHECK(scaled.area.height() == 225.0f);
        CHECK(scaled.hue.height() == 18.0f);
        CHECK(scaled.before.width() == 42.0f);
        CHECK(measure(colour_picker_props{}, false, large) == math::vec2(380.0f, scaled.size.y));
        // measure() has hex for an 8-bit colour and a float one, none for an HDR colour.
        const token_set normal = make_token_set(kit_test::builtin("Midnight"));
        CHECK(measure(colour_picker_props{.hdr = true}, true, normal).y ==
          arrange_colour_picker(math::vec2(0.0f), true, false, false, normal).size.y);
    }

    /*=======================================================================*/
    // Colour picker: behaviour

    TEST_CASE("colour_picker - a press on the area sets saturation and value there, a drag is one edit") {
        kit_test::kit_test_frame frame;
        theme_colour value = {0x80, 0x80, 0x80, 0xff};
        edit_log log = {};
        const rect bounds = rect::at(ORIGIN, math::vec2(1.0f, 1.0f));
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                log.add(colour_picker("picker", value, {}, bounds));
            });
        };
        draw();
        const colour_picker_parts parts = parts_at_100(true, false, true);
        CHECK(recorded(frame, "picker").kind == widget_kind::COLOUR_PICKER);
        CHECK(recorded(frame, "area").kind == widget_kind::COLOUR_SLIDER);
        CHECK(recorded(frame, "area").bounds == parts.area);
        CHECK(frame.kit().record().text_of(recorded(frame, "area")) == "Saturation and value");
        CHECK(frame.kit().record().find("before") == nullptr);
        // A grey shows hue 0: a press at half saturation and 0.8 value of the handle's travel gives that red.
        const rect travel = handle_travel_at_100(parts.area);
        press(frame, at_share(travel, 0.5f, 0.2f), draw);
        const math::vec2 pressed = share_at(travel, at_share(travel, 0.5f, 0.2f));
        CHECK(value == colour_of_hsv(hsv_colour{0.0f, pressed.x, 1.0f - pressed.y}, 0xff));
        CHECK(pressed.x == doctest::Approx(0.5f).epsilon(0.01));
        CHECK(pressed.y == doctest::Approx(0.2f).epsilon(0.03));
        CHECK(log.started == 1);
        CHECK(log.changed == 1);
        CHECK(log.committed == 0);
        // Dragged on, held past the area's edge: the value follows, still one edit.
        frame.set_mouse(at_share(parts.area, 1.5f, -0.5f), true);
        draw();
        CHECK(value == colour_of_hsv(hsv_colour{0.0f, 1.0f, 1.0f}, 0xff));
        CHECK(log.started == 1);
        CHECK(log.changed == 2);
        release(frame, at_share(parts.area, 1.5f, -0.5f), draw);
        CHECK(log.committed == 1);
        CHECK(log.cancelled == 0);
        // A drag that ends on the colour it started from (pressed at the middle, dragged back past the corner) ends
        // cancelled, not committed.
        press(frame, at_share(parts.area, 0.5f, 0.5f), draw);
        CHECK(log.started == 2);
        frame.set_mouse(at_share(parts.area, 1.5f, -0.5f), true);
        draw();
        CHECK(value == colour_of_hsv(hsv_colour{0.0f, 1.0f, 1.0f}, 0xff));
        release(frame, at_share(parts.area, 1.5f, -0.5f), draw);
        CHECK(log.started == 2);
        CHECK(log.committed == 1);
        CHECK(log.cancelled == 1);
    }

    TEST_CASE("colour_picker - Escape during a drag puts back the colour it started from, the edit cancelled") {
        kit_test::kit_test_frame frame;
        enable_keyboard();
        const theme_colour start = {0x30, 0x60, 0x90, 0xff};
        theme_colour value = start;
        edit_log log = {};
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                log.add(colour_picker("picker", value, {}, rect::at(ORIGIN, math::vec2(1.0f, 1.0f))));
            });
        };
        draw();
        const colour_picker_parts parts = parts_at_100(true, false, true);
        press(frame, at_share(parts.hue, 0.1f, 0.5f), draw);
        frame.set_mouse(at_share(parts.hue, 0.2f, 0.5f), true);
        draw();
        CHECK(value != start);
        kit_test::key(ImGuiKey_Escape, true);
        draw();
        kit_test::key(ImGuiKey_Escape, false);
        CHECK(value == start);
        CHECK(log.started == 1);
        CHECK(log.cancelled == 1);
        CHECK(log.committed == 0);
        // The release that follows changes nothing more.
        release(frame, at_share(parts.hue, 0.2f, 0.5f), draw);
        CHECK(value == start);
        CHECK(log.committed == 0);
    }

    TEST_CASE("colour_picker - the hue strip turns the hue, a grey and black keep the hue they were dragged to") {
        kit_test::kit_test_frame frame;
        theme_colour value = {0xff, 0x00, 0x00, 0xff};
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                (void) colour_picker("picker", value, {}, rect::at(ORIGIN, math::vec2(1.0f, 1.0f)));
            });
        };
        draw();
        const colour_picker_parts parts = parts_at_100(true, false, true);
        // A third of the way: green, saturation and value kept.
        const math::vec2 third = at_share(parts.hue, 1.0f / 3.0f, 0.5f);
        click(frame, third, draw);
        const hsv_colour green = {share_at(parts.hue, third).x, 1.0f, 1.0f};
        CHECK(value == colour_of_hsv(green, 0xff));
        CHECK(value.g == 255);
        CHECK(value.b == 0);
        // Saturation down to nothing (a grey), then up again: the hue comes back green, not red.
        click(frame, at_share(parts.area, 0.0f, 0.5f), draw);
        CHECK(value.r == value.g);
        CHECK(value.g == value.b);
        drag(frame, at_share(parts.area, 0.5f, 0.5f), at_share(parts.area, 2.0f, 0.5f), draw);
        CHECK(value.g > value.r);
        CHECK(value.g > value.b);
        // Value down to black, then up: the hue and the saturation come back.
        drag(frame, at_share(parts.area, 0.5f, 0.5f), at_share(parts.area, 2.0f, 2.0f), draw);
        CHECK(value == theme_colour{0, 0, 0, 0xff});
        drag(frame, at_share(parts.area, 0.5f, 0.5f), at_share(parts.area, 2.0f, -1.0f), draw);
        CHECK(value == colour_of_hsv(green, 0xff));
        // A grey or black written from outside (a field, an undo, an agent) keeps the hue shown too: a drag out of it
        // finds green again, never red (a grey's own hue).
        for (const theme_colour outside : {theme_colour{0x80, 0x80, 0x80, 0xff}, theme_colour{0, 0, 0, 0xff}}) {
            value = outside;
            draw();
            drag(frame, at_share(parts.area, 0.5f, 0.5f), at_share(parts.area, 2.0f, -1.0f), draw);
            CHECK(value == colour_of_hsv(green, 0xff));
        }
    }

    TEST_CASE("colour_picker - the alpha strip, without alpha no strip, three channels and the alpha kept") {
        kit_test::kit_test_frame frame;
        theme_colour value = {0x10, 0x20, 0x30, 0xff};
        bool alpha = true;
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                (void) colour_picker("picker", value, {.alpha = alpha}, rect::at(ORIGIN, math::vec2(1.0f, 1.0f)));
            });
        };
        draw();
        const colour_picker_parts parts = parts_at_100(true, false, true);
        CHECK(recorded(frame, "alpha").bounds == parts.alpha);
        const math::vec2 middle = at_share(parts.alpha, 0.5f, 0.5f);
        click(frame, middle, draw);
        const u8 half = static_cast<u8>(std::lround(share_at(parts.alpha, middle).x * 255.0f));
        CHECK(half >= 127);
        CHECK(half <= 128);
        CHECK(value.a == half);
        CHECK(value.r == 0x10);
        // A translucent colour's hex has its alpha.
        CHECK(frame.kit().record().text_of(recorded(frame, "##hex")) == std::format("#102030{:02x}", half));
        CHECK(frame.kit().record().text_of(recorded(frame, "channels")) == "R G B A");
        alpha = false;
        draw();
        CHECK(frame.kit().record().find("alpha") == nullptr);
        CHECK(frame.kit().record().text_of(recorded(frame, "channels")) == "R G B");
        // A hex with an alpha leaves the colour's own alpha as it is.
        enter_text(recorded(frame, "##hex").id, "#40506070", draw);
        CHECK(value == theme_colour{0x40, 0x50, 0x60, half});
    }

    TEST_CASE("colour_picker - the before chip puts its colour back in one edit, the hex and the channels write") {
        kit_test::kit_test_frame frame;
        theme_colour value = {0xff, 0xe2, 0xb8, 0xff};
        edit_log log = {};
        const colour_picker_props props = {.before = std::array<f32, 4>{0x10, 0x20, 0x30, 0xff}};
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                log.add(colour_picker("picker", value, props, rect::at(ORIGIN, math::vec2(1.0f, 1.0f))));
            });
        };
        draw();
        const colour_picker_parts parts = parts_at_100(true, true, true);
        const record_item &before = recorded(frame, "before");
        CHECK(before.bounds == parts.before);
        CHECK(before.kind == widget_kind::BUTTON);
        CHECK(recorded(frame, "now").bounds == parts.now);
        // Each chip shows its colour.
        const ImGuiWindow *window = frame.frame([&] {
            (void) colour_picker("picker", value, props, rect::at(ORIGIN, math::vec2(1.0f, 1.0f)));
        });
        const ImDrawList &list = kit_test::window_draw_list(window);
        CHECK(kit_test::near(kit_test::vertex_bounds(list, theme_colour{0x10, 0x20, 0x30, 0xff}), parts.before));
        // A button: the hand under the pointer.
        frame.set_mouse(parts.before.centre(), false);
        draw();
        draw();
        CHECK(ImGui::GetMouseCursor() == ImGuiMouseCursor_Hand);
        click(frame, parts.before.centre(), draw);
        CHECK(value == theme_colour{0x10, 0x20, 0x30, 0xff});
        CHECK(log.started == 1);
        CHECK(log.committed == 1);
        // Pressed again it changes nothing and reports nothing.
        click(frame, parts.before.centre(), draw);
        CHECK(log.started == 1);
        // The hex: a colour that parses is written; text that is no colour is cancelled.
        enter_text(recorded(frame, "##hex").id, "#abcdef", draw);
        CHECK(value == theme_colour{0xab, 0xcd, 0xef, 0xff});
        CHECK(log.committed == 2);
        enter_text(recorded(frame, "##hex").id, "#nothex", draw);
        CHECK(value == theme_colour{0xab, 0xcd, 0xef, 0xff});
        CHECK(log.cancelled == 1);
        // A channel typed: a whole number 0 to 255.
        enter_text(recorded(frame, "##y").id, "300", draw);
        CHECK(value.g == 255);
        enter_text(recorded(frame, "##z").id, "12.4", draw);
        CHECK(value.b == 12);
        // The area follows a colour a field wrote: its hue now that of the new colour.
        draw();
        const hsv_colour expected = to_hsv(0xab / 255.0f, 1.0f, 12.0f / 255.0f);
        drag(frame, at_share(parts.area, 0.5f, 0.5f), at_share(parts.area, 2.0f, -1.0f), draw);
        CHECK(value == colour_of_hsv(hsv_colour{expected.h, 1.0f, 1.0f}, 0xff));
    }

    TEST_CASE("regression - #331 the colour picker's area and strips show the arrow, the forbidden sign disabled") {
        // A surface the pointer picks a point on and drags across keeps the arrow under the pointer and through its
        // drag; disabled, it shows the forbidden sign, as the gradient bar and every button-like control do.
        kit_test::kit_test_frame frame;
        theme_colour value = {0x40, 0x80, 0xc0, 0x80};
        bool disabled = false;
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                const disabled_scope off(disabled);
                (void) colour_picker("picker", value, {}, rect::at(ORIGIN, math::vec2(1.0f, 1.0f)));
            });
        };
        draw();
        const colour_picker_parts parts = parts_at_100(true, false, true);
        REQUIRE(recorded(frame, "area").bounds == parts.area);
        REQUIRE(recorded(frame, "hue").bounds == parts.hue);
        REQUIRE(recorded(frame, "alpha").bounds == parts.alpha);
        const auto pointer_at = [&](const math::vec2 &at) {
            frame.set_mouse(at, false);
            draw();
            draw();
            return ImGui::GetMouseCursor();
        };
        const std::array<math::vec2, 3> surfaces = {
          at_share(parts.area, 0.5f, 0.5f),
          at_share(parts.hue, 0.5f, 0.5f),
          at_share(parts.alpha, 0.5f, 0.5f),
        };
        for (const math::vec2 &at : surfaces) {
            CAPTURE(at.x);
            CAPTURE(at.y);
            CHECK(pointer_at(at) == ImGuiMouseCursor_Arrow);
        }
        // Held and dragged off the area: still the arrow.
        press(frame, surfaces[0], draw);
        CHECK(ImGui::GetMouseCursor() == ImGuiMouseCursor_Arrow);
        frame.set_mouse(at_share(parts.area, 0.9f, 0.1f), true);
        draw();
        CHECK(ImGui::GetMouseCursor() == ImGuiMouseCursor_Arrow);
        release(frame, at_share(parts.area, 0.9f, 0.1f), draw);
        disabled = true;
        for (const math::vec2 &at : surfaces) {
            CAPTURE(at.x);
            CAPTURE(at.y);
            CHECK(pointer_at(at) == ImGuiMouseCursor_NotAllowed);
        }
    }

    TEST_CASE("colour_picker - an HDR colour keeps its intensity through the area, without hdr held to 0 to 1") {
        kit_test::kit_test_frame frame;
        std::array<f32, 4> glow = {2.0f, 1.0f, 0.5f, 1.0f};
        colour_picker_props props = {.hdr = true};
        edit_log log = {};
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                log.add(colour_picker("glow", std::span<f32>(glow), props, rect::at(ORIGIN, math::vec2(1.0f, 1.0f))));
            });
        };
        draw();
        // No hex spells an HDR colour; its channels are as stored.
        CHECK(frame.kit().record().find("##hex") == nullptr);
        CHECK(frame.kit().record().text_of(recorded(frame, "##x")) == "2");
        const colour_picker_parts parts = parts_at_100(true, false, false);
        // Half the value at the same hue and saturation: every channel halves, the intensity (2) kept.
        const hsv_colour shown = to_hsv(1.0f, 0.5f, 0.25f);
        const rect travel = handle_travel_at_100(parts.area);
        const math::vec2 half = at_share(travel, shown.s, 0.5f);
        click(frame, half, draw);
        const math::vec3 rgb = to_rgb(hsv_colour{shown.h, share_at(travel, half).x, 1.0f - share_at(travel, half).y});
        CHECK(glow[0] == doctest::Approx(rgb.x * 2.0f));
        CHECK(glow[1] == doctest::Approx(rgb.y * 2.0f));
        CHECK(glow[2] == doctest::Approx(rgb.z * 2.0f));
        CHECK(glow[0] == doctest::Approx(1.0f));
        CHECK(glow[3] == 1.0f);
        // And back up: the intensity was kept, so the value at the top gives 2 again.
        click(frame, at_share(travel, shown.s, 0.0f), draw);
        CHECK(glow[0] == doctest::Approx(2.0f));
        CHECK(log.committed == 2);
        // A channel typed past 1 stays.
        enter_text(recorded(frame, "##y").id, "3.5", draw);
        CHECK(glow[1] == 3.5f);
        // Without hdr: a hex, and channels held to 0 to 1.
        props.hdr = false;
        glow = {0.5f, 0.25f, 1.0f, 1.0f};
        draw();
        CHECK(frame.kit().record().text_of(recorded(frame, "##hex")) == "#8040ff");
        enter_text(recorded(frame, "##x").id, "4", draw);
        CHECK(glow[0] == 1.0f);
        enter_text(recorded(frame, "##hex").id, "#ff0000", draw);
        CHECK(glow[0] == 1.0f);
        CHECK(glow[1] == 0.0f);
        // Three channels: no alpha strip.
        std::array<f32, 3> tint = {0.2f, 0.4f, 0.6f};
        (void) frame.frame([&] {
            (void) colour_picker("tint", std::span<f32>(tint), {}, rect::at(ORIGIN, math::vec2(1.0f, 1.0f)));
        });
        CHECK(frame.kit().record().find("alpha") == nullptr);
        // Another count asserts and draws nothing.
        conjure::testing::expect_assert asserts = {};
        std::array<f32, 2> two = {};
        (void) frame.frame([&] {
            CHECK(colour_picker("two", std::span<f32>(two)) == edit_result{});
        });
        CHECK(asserts.count() == 1);
        CHECK(frame.kit().record().find("two") == nullptr);
    }

    TEST_CASE("colour_picker - steady frames allocate nothing, no stock item or canary, every built-in theme at 100 "
      "and 150 % [kit_conformance]") {
        kit_test::kit_test_frame frame(math::vec2(800.0f, 700.0f));
        frame.kit().set_canary_enabled(true);
        theme_colour value = {0x4c, 0x8d, 0xff, 0xc0};
        std::array<f32, 4> glow = {2.0f, 1.0f, 0.5f, 1.0f};
        std::vector<theme_gradient_stop> stops = {
          {theme_colour{0x2f, 0x4b, 0x7f, 0xff}, 0.0f},
          {theme_colour{0x3e, 0x72, 0xcf, 0x80}, 0.5f},
          {theme_colour{0x6a, 0x4f, 0xc8, 0xff}, 1.0f},
        };
        const std::function<void()> body = [&] {
            const stock_canary_scope canary;
            (void) colour_picker("picker", value, {.before = std::array<f32, 4>{1.0f, 2.0f, 3.0f, 255.0f}},
              rect::at(ORIGIN, math::vec2(1.0f, 1.0f)));
            (void) colour_picker("glow", std::span<f32>(glow), {.hdr = true},
              rect::at(math::vec2(400.0f, 10.0f), math::vec2(1.0f, 1.0f)));
            (void) gradient_stops("gradient", stops, {},
              rect::at(math::vec2(10.0f, 420.0f), math::vec2(340.0f, 61.0f)));
        };
        kit_test::kit_probe_scope probe;
        for (const std::string_view name : kit_test::builtin_theme_names()) {
            for (const f32 scale : SCALES) {
                CAPTURE(name);
                CAPTURE(scale);
                frame.kit().apply_theme(kit_test::builtin(name), scale);
                (void) frame.frame(body);
                (void) frame.frame(body);
                probe.reset();
                (void) frame.frame(body);
                CHECK(frame.last_canary().vertices == 0);
                CHECK(kit_test::canary_vertices() == 0);
                CHECK(probe.stock_items() == 0);
                CHECK(probe.kit_items() > 0);
                CHECK(frame.kit().record().count(widget_kind::COLOUR_SLIDER) >= 7);
                CHECK(frame.kit().record().count(widget_kind::GRADIENT_STOP) == 3);
            }
        }
        frame.kit().apply_theme(kit_test::builtin("Midnight"));
        (void) frame.frame(body);
        (void) frame.frame(body);
        CONJURE_CHECK_NO_ALLOCATIONS((void) frame.frame(body));
    }

    TEST_CASE("colour_swatch - its picker popup, open: no stock item or canary in every built-in theme at 100 and 150 "
      "% [kit_conformance]") {
        // 3.16.7 item 5 for the popup the swatch opens (the inspector's colours, the Theme editor's, a gradient
        // stop's).
        kit_test::kit_test_frame frame(math::vec2(800.0f, 700.0f));
        frame.kit().set_canary_enabled(true);
        theme_colour value = {0x4c, 0x8d, 0xff, 0xc0};
        const rect bounds = rect::at(ORIGIN, math::vec2(198.0f, 22.0f));
        const std::function<void()> body = [&] {
            const stock_canary_scope canary;
            (void) colour_swatch("swatch", value, {}, bounds);
        };
        (void) frame.frame(body);
        ImGui::ActivateItemByID(recorded(frame, "swatch").id);
        (void) frame.frame(body);
        (void) frame.frame(body);
        REQUIRE(frame.kit().record().count(widget_kind::COLOUR_PICKER) == 1);
        kit_test::kit_probe_scope probe;
        for (const std::string_view name : kit_test::builtin_theme_names()) {
            for (const f32 scale : SCALES) {
                CAPTURE(name);
                CAPTURE(scale);
                frame.kit().apply_theme(kit_test::builtin(name), scale);
                (void) frame.frame(body);
                (void) frame.frame(body);
                probe.reset();
                (void) frame.frame(body);
                CHECK(frame.kit().record().count(widget_kind::COLOUR_PICKER) == 1);
                CHECK(frame.last_canary().vertices == 0);
                CHECK(kit_test::canary_vertices() == 0);
                CHECK(probe.stock_items() == 0);
                CHECK(probe.kit_items() > 0);
            }
        }
        CHECK(frame.kit().canary_warnings() == 0);
    }

    /*=======================================================================*/
    // Gradient stops

    TEST_CASE("gradient_colour - the end colours hold, a stretch mixes its two stops, transparent without stops") {
        const std::array<theme_gradient_stop, 3> stops = {{
            {theme_colour{0, 0, 0, 255}, 0.2f},
            {theme_colour{200, 100, 0, 255}, 0.6f},
            {theme_colour{0, 0, 200, 0}, 1.0f},
        }};
        CHECK(gradient_colour(stops, 0.0f) == stops[0].colour);
        CHECK(gradient_colour(stops, 0.2f) == stops[0].colour);
        CHECK(gradient_colour(stops, 0.4f) == mix_theme_colours(stops[0].colour, stops[1].colour, 0.5f));
        CHECK(gradient_colour(stops, 0.8f) == mix_theme_colours(stops[1].colour, stops[2].colour, 0.5f));
        CHECK(gradient_colour(stops, 1.5f) == stops[2].colour);
        CHECK(gradient_colour(stops, std::numeric_limits<f32>::quiet_NaN()) == stops[0].colour);
        CHECK(gradient_colour({}, 0.5f) == theme_colour{0, 0, 0, 0});
        // Two stops at one place: the later one from there on.
        const std::array<theme_gradient_stop, 2> sharp = {{
            {theme_colour{255, 0, 0, 255}, 0.5f}, {theme_colour{0, 255, 0, 255}, 0.5f},
        }};
        CHECK(gradient_colour(sharp, 0.25f) == sharp[0].colour);
        CHECK(gradient_colour(sharp, 0.75f) == sharp[1].colour);
    }

    TEST_CASE("arrange_gradient_stops - the bar inset half a handle, the handles under it, the selected stop's row") {
        const token_set tokens = make_token_set(kit_test::builtin("Midnight"));
        const rect bounds = rect::at(math::vec2(10.0f, 20.0f), math::vec2(340.0f, 61.0f));
        const gradient_stops_parts parts = arrange_gradient_stops(bounds, tokens);
        CHECK(parts.bar == rect{math::vec2(15.0f, 20.0f), math::vec2(345.0f, 42.0f)});
        CHECK(parts.handles == rect{math::vec2(10.0f, 43.0f), math::vec2(350.0f, 53.0f)});
        CHECK(parts.remove == rect{math::vec2(328.0f, 59.0f), math::vec2(350.0f, 81.0f)});
        CHECK(parts.position == rect{math::vec2(259.0f, 59.0f), math::vec2(322.0f, 81.0f)});
        CHECK(parts.colour == rect{math::vec2(10.0f, 59.0f), math::vec2(253.0f, 81.0f)});
        CHECK(parts.size == math::vec2(340.0f, 61.0f));
        CHECK(measure(gradient_stops_props{.width = 340.0f}, fixed_text_metrics(), tokens) == parts.size);
        // A handle is centred on its stop's place along the bar, whole pixels.
        CHECK(gradient_handle(parts.bar, parts.handles, 0.0f, tokens) == rect{math::vec2(10.0f, 43.0f),
          math::vec2(20.0f, 53.0f)});
        CHECK(gradient_handle(parts.bar, parts.handles, 1.0f, tokens).max.x == 350.0f);
        CHECK(gradient_handle(parts.bar, parts.handles, 0.5f, tokens).centre().x == 180.0f);
        // Narrower than its parts, nothing inverts.
        const gradient_stops_parts narrow = arrange_gradient_stops(rect::at(math::vec2(0.0f), math::vec2(4.0f, 61.0f)),
          tokens);
        for (const rect *part : {&narrow.bar, &narrow.handles, &narrow.colour, &narrow.position, &narrow.remove}) {
            CHECK(part->max.x >= part->min.x);
        }
    }

    TEST_CASE("gradient_stops - a handle selects, a drag moves it between its neighbours, Escape puts it back") {
        kit_test::kit_test_frame frame;
        enable_keyboard();
        std::vector<theme_gradient_stop> stops = {
          {theme_colour{255, 0, 0, 255}, 0.0f},
          {theme_colour{0, 255, 0, 255}, 0.5f},
          {theme_colour{0, 0, 255, 255}, 1.0f},
        };
        edit_log log = {};
        const rect bounds = rect::at(math::vec2(10.0f, 20.0f), math::vec2(340.0f, 61.0f));
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                log.add(gradient_stops("gradient", stops, {}, bounds));
            });
        };
        draw();
        const gradient_stops_parts parts = arrange_gradient_stops(bounds, frame.kit().tokens());
        CHECK(recorded(frame, "gradient").kind == widget_kind::GRADIENT);
        CHECK(frame.kit().record().count(widget_kind::GRADIENT_STOP) == 3);
        // The first stop is selected at first: its position in the field, its edge the accent.
        const theme_colour accent = frame.kit().tokens().colour(colour_token::ACCENT);
        CHECK(frame.kit().record().text_of(recorded(frame, "##position")) == "0.00");
        const auto handle_line = [&](usize index) {
            usize seen = 0;
            for (const record_item &item : frame.kit().record().items()) {
                if (item.kind == widget_kind::GRADIENT_STOP && seen++ == index) {
                    return item.line;
                }
            }
            return colour_token::CLEAR;
        };
        CHECK(handle_line(0) == colour_token::ACCENT);
        CHECK(handle_line(1) == colour_token::MUTED);
        (void) accent;
        // A press on the middle handle selects it.
        const rect middle = gradient_handle(parts.bar, parts.handles, 0.5f, frame.kit().tokens());
        click(frame, middle.centre(), draw);
        draw();
        CHECK(frame.kit().record().text_of(recorded(frame, "##position")) == "0.50");
        CHECK(handle_line(1) == colour_token::ACCENT);
        CHECK(handle_line(0) == colour_token::MUTED);
        CHECK(log.started == 0);
        // Dragged right, it stops at its neighbour; one edit committed at the release.
        press(frame, middle.centre(), draw);
        frame.set_mouse(math::vec2(parts.bar.max.x + 50.0f, middle.centre().y), true);
        draw();
        CHECK(stops[1].position == 1.0f);
        CHECK(log.started == 1);
        const math::vec2 seventh = at_share(parts.bar, 0.7f, 0.5f);
        const f32 there = share_at(parts.bar, seventh).x;
        frame.set_mouse(seventh, true);
        draw();
        CHECK(stops[1].position == there);
        release(frame, seventh, draw);
        CHECK(log.committed == 1);
        CHECK(log.started == 1);
        // Dragged again and Escape: back where the drag started, cancelled.
        const rect moved = gradient_handle(parts.bar, parts.handles, stops[1].position, frame.kit().tokens());
        press(frame, moved.centre(), draw);
        const f32 start = stops[1].position;
        frame.set_mouse(at_share(parts.bar, 0.2f, 0.5f), true);
        draw();
        CHECK(stops[1].position == share_at(parts.bar, at_share(parts.bar, 0.2f, 0.5f)).x);
        kit_test::key(ImGuiKey_Escape, true);
        draw();
        kit_test::key(ImGuiKey_Escape, false);
        CHECK(stops[1].position == start);
        CHECK(log.cancelled == 1);
        release(frame, at_share(parts.bar, 0.2f, 0.5f), draw);
        CHECK(stops[1].position == start);
        CHECK(log.committed == 1);
    }

    TEST_CASE("gradient_stops - a press on the bar adds a stop there in the gradient's colour, up to the most") {
        kit_test::kit_test_frame frame;
        std::vector<theme_gradient_stop> stops = {
          {theme_colour{0, 0, 0, 255}, 0.0f},
          {theme_colour{200, 100, 0, 255}, 1.0f},
        };
        gradient_stops_props props = {.maxStops = 3};
        edit_log log = {};
        const rect bounds = rect::at(math::vec2(10.0f, 20.0f), math::vec2(340.0f, 61.0f));
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                log.add(gradient_stops("gradient", stops, props, bounds));
            });
        };
        draw();
        const gradient_stops_parts parts = arrange_gradient_stops(bounds, frame.kit().tokens());
        const std::vector<theme_gradient_stop> before = stops;
        const math::vec2 quarter = at_share(parts.bar, 0.25f, 0.5f);
        const f32 place = share_at(parts.bar, quarter).x;
        click(frame, quarter, draw);
        REQUIRE(stops.size() == 3);
        CHECK(stops[1].position == place);
        CHECK(stops[1].colour == gradient_colour(before, place));
        CHECK(stops[1].colour != stops[0].colour);
        CHECK(log.started == 1);
        CHECK(log.committed == 1);
        // The new stop is the selected one.
        draw();
        CHECK(recorded(frame, "##position").kind == widget_kind::NUMBER_FIELD);
        CHECK(frame.kit().record().text_of(recorded(frame, "##position")) == "0.25");
        // At the most, a press adds nothing.
        click(frame, at_share(parts.bar, 0.75f, 0.5f), draw);
        CHECK(stops.size() == 3);
        CHECK(log.committed == 1);
    }

    TEST_CASE("regression - gradient_stops shows the hand where a click adds a stop, scrub arrows over a handle") {
        // #331: the bar adds a stop on a click (the hand while it can), a handle drags sideways (the horizontal resize
        // under the pointer and through its drag, as a number field), and disabled both show the forbidden sign.
        kit_test::kit_test_frame frame;
        std::vector<theme_gradient_stop> stops = {
          {theme_colour{0, 0, 0, 255}, 0.0f},
          {theme_colour{200, 100, 0, 255}, 1.0f},
        };
        gradient_stops_props props = {.maxStops = 3};
        bool disabled = false;
        const rect bounds = rect::at(math::vec2(10.0f, 20.0f), math::vec2(340.0f, 61.0f));
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                const disabled_scope off(disabled);
                (void) gradient_stops("gradient", stops, props, bounds);
            });
        };
        draw();
        const gradient_stops_parts parts = arrange_gradient_stops(bounds, frame.kit().tokens());
        const auto pointer_at = [&](const math::vec2 &at) {
            frame.set_mouse(at, false);
            draw();
            draw();
            return ImGui::GetMouseCursor();
        };
        const math::vec2 middle = at_share(parts.bar, 0.5f, 0.5f);
        const rect last = gradient_handle(parts.bar, parts.handles, 1.0f, frame.kit().tokens());
        CHECK(pointer_at(middle) == ImGuiMouseCursor_Hand);
        CHECK(pointer_at(last.centre()) == ImGuiMouseCursor_ResizeEW);
        // Pressed and dragged off the handle, the arrows stay with the drag.
        press(frame, last.centre(), draw);
        CHECK(ImGui::GetMouseCursor() == ImGuiMouseCursor_ResizeEW);
        frame.set_mouse(math::vec2(last.centre().x, bounds.max.y + 80.0f), true);
        draw();
        CHECK(ImGui::GetMouseCursor() == ImGuiMouseCursor_ResizeEW);
        release(frame, math::vec2(last.centre().x, bounds.max.y + 80.0f), draw);
        // At the most stops a click on the bar adds nothing: the arrow.
        props.maxStops = 2;
        CHECK(pointer_at(middle) == ImGuiMouseCursor_Arrow);
        props.maxStops = 3;
        // Disabled: the forbidden sign over the bar and over a handle.
        disabled = true;
        CHECK(pointer_at(middle) == ImGuiMouseCursor_NotAllowed);
        CHECK(pointer_at(last.centre()) == ImGuiMouseCursor_NotAllowed);
    }

    TEST_CASE("gradient_stops - remove and Delete take the selected stop, never below the least, the arrows nudge") {
        kit_test::kit_test_frame frame;
        enable_keyboard();
        std::vector<theme_gradient_stop> stops = {
          {theme_colour{255, 0, 0, 255}, 0.0f},
          {theme_colour{0, 255, 0, 255}, 0.5f},
          {theme_colour{0, 0, 255, 255}, 1.0f},
        };
        edit_log log = {};
        const rect bounds = rect::at(math::vec2(10.0f, 20.0f), math::vec2(340.0f, 61.0f));
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                log.add(gradient_stops("gradient", stops, {}, bounds));
            });
        };
        draw();
        const gradient_stops_parts parts = arrange_gradient_stops(bounds, frame.kit().tokens());
        // The middle stop selected and nudged with the keyboard on its handle.
        const rect middle = gradient_handle(parts.bar, parts.handles, 0.5f, frame.kit().tokens());
        click(frame, middle.centre(), draw);
        const record_item *middleItem = nullptr;
        for (const record_item &item : frame.kit().record().items()) {
            if (item.kind == widget_kind::GRADIENT_STOP && item.bounds == middle) {
                middleItem = &item;
            }
        }
        REQUIRE(middleItem != nullptr);
        ImGui::SetFocusID(middleItem->id, ImGui::GetCurrentContext()->NavWindow);
        ImGui::GetCurrentContext()->NavCursorVisible = true;
        draw();
        tap(ImGuiKey_RightArrow, draw);
        CHECK(stops[1].position == doctest::Approx(0.5f + GRADIENT_NUDGE));
        CHECK(log.committed == 1);
        CHECK(log.started == 1);
        tap(ImGuiKey_LeftArrow, draw);
        tap(ImGuiKey_LeftArrow, draw);
        CHECK(stops[1].position == doctest::Approx(0.5f - GRADIENT_NUDGE));
        CHECK(log.committed == 3);
        // Delete takes the stop the keyboard is on.
        tap(ImGuiKey_Delete, draw);
        REQUIRE(stops.size() == 2);
        CHECK(stops[0].colour == theme_colour{255, 0, 0, 255});
        CHECK(stops[1].colour == theme_colour{0, 0, 255, 255});
        CHECK(log.committed == 4);
        // At the least (2) the remove button is disabled and presses nothing.
        draw();
        CHECK(recorded(frame, "remove").has(item_state_flags::DISABLED));
        click(frame, parts.remove.centre(), draw);
        CHECK(stops.size() == 2);
        // With three again, the remove button takes the selected stop.
        stops.insert(stops.begin() + 1, theme_gradient_stop{theme_colour{1, 2, 3, 255}, 0.4f});
        click(frame, gradient_handle(parts.bar, parts.handles, 0.4f, frame.kit().tokens()).centre(), draw);
        click(frame, parts.remove.centre(), draw);
        REQUIRE(stops.size() == 2);
        CHECK(stops[1].colour == theme_colour{0, 0, 255, 255});
    }

    TEST_CASE("gradient_stops - #423 an arrow key held on a handle is one drag, the next press another") {
        kit_test::kit_test_frame frame;
        enable_keyboard();
        std::vector<theme_gradient_stop> stops = {
          {theme_colour{255, 0, 0, 255}, 0.0f},
          {theme_colour{0, 255, 0, 255}, 0.5f},
          {theme_colour{0, 0, 255, 255}, 1.0f},
        };
        std::vector<u64> drags = {};
        const rect bounds = rect::at(math::vec2(10.0f, 20.0f), math::vec2(340.0f, 61.0f));
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                if (gradient_stops("gradient", stops, {}, bounds).changed) {
                    drags.push_back(drag_of_frame());
                }
            });
        };
        draw();
        const gradient_stops_parts parts = arrange_gradient_stops(bounds, frame.kit().tokens());
        const rect middle = gradient_handle(parts.bar, parts.handles, 0.5f, frame.kit().tokens());
        click(frame, middle.centre(), draw);
        const record_item *item = nullptr;
        for (const record_item &candidate : frame.kit().record().items()) {
            if (candidate.kind == widget_kind::GRADIENT_STOP && candidate.bounds == middle) {
                item = &candidate;
            }
        }
        REQUIRE(item != nullptr);
        ImGui::SetFocusID(item->id, ImGui::GetCurrentContext()->NavWindow);
        ImGui::GetCurrentContext()->NavCursorVisible = true;
        draw();
        drags.clear();
        kit_test::key(ImGuiKey_RightArrow, true);
        for (int index = 0; index < 60; ++index) {
            draw();
        }
        kit_test::key(ImGuiKey_RightArrow, false);
        draw();
        REQUIRE(drags.size() > 2);
        CHECK(drags.front() != 0);
        CHECK(std::ranges::count(drags, drags.front()) == std::ssize(drags));
        const u64 held = drags.front();
        drags.clear();
        tap(ImGuiKey_LeftArrow, draw);
        REQUIRE(drags.size() == 1);
        CHECK(drags[0] != 0);
        CHECK(drags[0] != held);
    }

    TEST_CASE("gradient_stops - the position field keeps a stop between its neighbours, the swatch edits its colour") {
        kit_test::kit_test_frame frame;
        std::vector<theme_gradient_stop> stops = {
          {theme_colour{255, 0, 0, 255}, 0.0f},
          {theme_colour{0, 255, 0, 255}, 0.5f},
          {theme_colour{0, 0, 255, 255}, 0.8f},
        };
        gradient_stops_props props = {.alpha = false};
        const rect bounds = rect::at(math::vec2(10.0f, 20.0f), math::vec2(340.0f, 61.0f));
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                (void) gradient_stops("gradient", stops, props, bounds);
            });
        };
        draw();
        const gradient_stops_parts parts = arrange_gradient_stops(bounds, frame.kit().tokens());
        click(frame, gradient_handle(parts.bar, parts.handles, 0.5f, frame.kit().tokens()).centre(), draw);
        CHECK(frame.kit().record().text_of(recorded(frame, "##position")) == "0.50");
        enter_text(recorded(frame, "##position").id, "0.95", draw);
        CHECK(stops[1].position == doctest::Approx(0.8f));
        enter_text(recorded(frame, "##position").id, "0.3", draw);
        CHECK(stops[1].position == doctest::Approx(0.3f));
        // The swatch opens the picker; its hex writes the stop's colour.
        click(frame, parts.colour.centre(), draw);
        draw();
        enter_text(recorded(frame, "##hex").id, "#123456", draw);
        CHECK(stops[1].colour == theme_colour{0x12, 0x34, 0x56, 0xff});
    }
    /*=======================================================================*/
    // Gradient stops: the review's regressions (phase 4a)

    TEST_CASE("regression - phase4a widgets-1 a press off a handle's centre selects it and moves nothing") {
        kit_test::kit_test_frame frame;
        enable_keyboard();
        std::vector<theme_gradient_stop> stops = {
          {theme_colour{255, 0, 0, 255}, 0.0f},
          {theme_colour{0, 255, 0, 255}, 0.55f},
          {theme_colour{0, 0, 255, 255}, 1.0f},
        };
        edit_log log = {};
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                log.add(gradient_stops("gradient", stops, {}, GRADIENT_BOUNDS));
            });
        };
        draw();
        const gradient_stops_parts parts = arrange_gradient_stops(GRADIENT_BOUNDS, frame.kit().tokens());
        // The stop at 0.55 lies at x 196.5, its handle 192 to 202: a click a pixel inside its left edge is 3.5 px off.
        const rect handle = gradient_handle(parts.bar, parts.handles, 0.55f, frame.kit().tokens());
        REQUIRE(handle == rect{math::vec2(192.0f, 43.0f), math::vec2(202.0f, 53.0f)});
        const math::vec2 offCentre(handle.min.x + 1.0f, handle.centre().y);
        click(frame, offCentre, draw);
        draw();
        CHECK(stops[1].position == 0.55f);
        CHECK(frame.kit().record().text_of(recorded(frame, "##position")) == "0.55");
        CHECK(log.started == 0);
        CHECK(log.changed == 0);
        CHECK(log.committed == 0);
        // Held there with the pointer wobbling under ImGui's drag threshold: still nothing.
        press(frame, offCentre, draw);
        frame.set_mouse(offCentre + math::vec2(3.0f, 0.0f), true);
        draw();
        CHECK(stops[1].position == 0.55f);
        release(frame, offCentre + math::vec2(3.0f, 0.0f), draw);
        CHECK(log.started == 0);
        // Dragged 33 px (a tenth of the bar), it moves a tenth from where it was, not to where the pointer is.
        press(frame, offCentre, draw);
        frame.set_mouse(offCentre + math::vec2(33.0f, 0.0f), true);
        draw();
        CHECK(stops[1].position == doctest::Approx(0.65f).epsilon(1e-5));
        release(frame, offCentre + math::vec2(33.0f, 0.0f), draw);
        CHECK(log.started == 1);
        CHECK(log.committed == 1);
        // Space on a handle the keyboard is on selects it and moves nothing, wherever the pointer rests (far right).
        focus_handle(frame, 0, draw);
        tap(ImGuiKey_Space, draw);
        draw();
        CHECK(stops[0].position == 0.0f);
        CHECK(frame.kit().record().text_of(recorded(frame, "##position")) == "0.00");
        CHECK(log.started == 1);
        CHECK(log.changed == 1);
    }

    TEST_CASE("regression - phase4a widgets-2 Insert on a handle adds a stop halfway to its neighbour and goes to it") {
        kit_test::kit_test_frame frame;
        enable_keyboard();
        std::vector<theme_gradient_stop> stops = {
          {theme_colour{255, 0, 0, 255}, 0.0f},
          {theme_colour{0, 255, 0, 255}, 0.5f},
          {theme_colour{0, 0, 255, 255}, 1.0f},
        };
        edit_log log = {};
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                log.add(gradient_stops("gradient", stops, {}, GRADIENT_BOUNDS));
            });
        };
        draw();
        focus_handle(frame, 0, draw);
        const std::vector<theme_gradient_stop> before = stops;
        tap(ImGuiKey_Insert, draw);
        REQUIRE(stops.size() == 4);
        CHECK(stops[1].position == doctest::Approx(0.25f));
        CHECK(stops[1].colour == gradient_colour(before, 0.25f));
        CHECK(log.started == 1);
        CHECK(log.committed == 1);
        // The new stop is selected, and the keyboard went on with its handle: Right nudges it, not the first.
        draw();
        CHECK(frame.kit().record().text_of(recorded(frame, "##position")) == "0.25");
        tap(ImGuiKey_RightArrow, draw);
        CHECK(stops[1].position == doctest::Approx(0.25f + GRADIENT_NUDGE));
        CHECK(stops[0].position == 0.0f);
        // At the most stops (four for a linear fill) Insert adds nothing.
        tap(ImGuiKey_Insert, draw);
        CHECK(stops.size() == 4);
        CHECK(log.committed == 2);

        // On the last stop it goes halfway to the one before.
        std::vector<theme_gradient_stop> pair = {
          {theme_colour{0, 0, 0, 255}, 0.0f},
          {theme_colour{200, 100, 0, 255}, 0.6f},
        };
        const std::function<void()> drawPair = [&] {
            (void) frame.frame([&] {
                (void) gradient_stops("pair", pair, {}, GRADIENT_BOUNDS);
            });
        };
        drawPair();
        drawPair();
        focus_handle(frame, 1, drawPair);
        tap(ImGuiKey_Insert, drawPair);
        REQUIRE(pair.size() == 3);
        CHECK(pair[1].position == doctest::Approx(0.3f));
        CHECK(pair[2].position == doctest::Approx(0.6f));
    }

    TEST_CASE("regression - phase4a widgets-7 Shift nudges ten times, Delete keeps the least, Escape on a still hold") {
        kit_test::kit_test_frame frame;
        enable_keyboard();
        std::vector<theme_gradient_stop> stops = {
          {theme_colour{255, 0, 0, 255}, 0.0f},
          {theme_colour{0, 255, 0, 255}, 0.5f},
          {theme_colour{0, 0, 255, 255}, 0.95f},
          {theme_colour{9, 9, 9, 255}, 1.0f},
        };
        edit_log log = {};
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                log.add(gradient_stops("gradient", stops, {}, GRADIENT_BOUNDS));
            });
        };
        draw();
        focus_handle(frame, 1, draw);
        // Shift with Right: ten nudges, one edit.
        kit_test::key(ImGuiMod_Shift, true);
        draw();
        tap(ImGuiKey_RightArrow, draw);
        CHECK(stops[1].position == doctest::Approx(0.5f + 10.0f * GRADIENT_NUDGE));
        CHECK(log.committed == 1);
        // Near its neighbour it stops there.
        focus_handle(frame, 2, draw);
        tap(ImGuiKey_RightArrow, draw);
        CHECK(stops[2].position == 1.0f);
        kit_test::key(ImGuiMod_Shift, false);
        draw();
        CHECK(log.committed == 2);

        // Delete on a gradient of two (the least) removes nothing and reports nothing.
        std::vector<theme_gradient_stop> pair = {
          {theme_colour{0, 0, 0, 255}, 0.0f},
          {theme_colour{200, 100, 0, 255}, 1.0f},
        };
        edit_log pairLog = {};
        const std::function<void()> drawPair = [&] {
            (void) frame.frame([&] {
                pairLog.add(gradient_stops("pair", pair, {}, GRADIENT_BOUNDS));
            });
        };
        drawPair();
        drawPair();
        focus_handle(frame, 0, drawPair);
        tap(ImGuiKey_Delete, drawPair);
        drawPair();
        CHECK(pair.size() == 2);
        CHECK(pairLog.started == 0);
        CHECK(pairLog.committed == 0);

        // A handle held and let go with Escape before it moved: nothing changed, nothing reported.
        const gradient_stops_parts parts = arrange_gradient_stops(GRADIENT_BOUNDS, frame.kit().tokens());
        const math::vec2 middle = gradient_handle(parts.bar, parts.handles, 1.0f, frame.kit().tokens()).centre();
        press(frame, middle - math::vec2(1.0f, 0.0f), drawPair);
        kit_test::key(ImGuiKey_Escape, true);
        drawPair();
        kit_test::key(ImGuiKey_Escape, false);
        release(frame, middle - math::vec2(1.0f, 0.0f), drawPair);
        drawPair();
        CHECK(pair[1].position == 1.0f);
        CHECK(pairLog.started == 0);
        CHECK(pairLog.changed == 0);
        CHECK(pairLog.cancelled == 0);
    }

    TEST_CASE("regression - phase4a widgets-7 a disabled gradient editor adds, selects and moves nothing") {
        kit_test::kit_test_frame frame;
        std::vector<theme_gradient_stop> stops = {
          {theme_colour{255, 0, 0, 255}, 0.0f},
          {theme_colour{0, 255, 0, 255}, 0.5f},
          {theme_colour{0, 0, 255, 255}, 1.0f},
        };
        edit_log log = {};
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                const disabled_scope off(true);
                log.add(gradient_stops("gradient", stops, {}, GRADIENT_BOUNDS));
            });
        };
        draw();
        const gradient_stops_parts parts = arrange_gradient_stops(GRADIENT_BOUNDS, frame.kit().tokens());
        const std::vector<theme_gradient_stop> before = stops;
        click(frame, at_share(parts.bar, 0.25f, 0.5f), draw);
        const rect middle = gradient_handle(parts.bar, parts.handles, 0.5f, frame.kit().tokens());
        drag(frame, middle.centre(), middle.centre() + math::vec2(60.0f, 0.0f), draw);
        CHECK(stops.size() == before.size());
        for (usize index = 0; index < stops.size(); ++index) {
            CAPTURE(index);
            CHECK(stops[index].position == before[index].position);
        }
        CHECK(frame.kit().record().text_of(recorded(frame, "##position")) == "0.00");
        CHECK(log.started == 0);
        CHECK(log.changed == 0);
        CHECK(handle_item(frame, 1).has(item_state_flags::DISABLED));
    }

    TEST_CASE("regression - phase4a widgets-8 stops at one place come apart both ways, the selected handle on top") {
        kit_test::kit_test_frame frame;
        const theme_colour green = {0, 255, 0, 255};
        const theme_colour blue = {0, 0, 255, 255};
        const std::vector<theme_gradient_stop> sharp = {
          {theme_colour{255, 0, 0, 255}, 0.0f},
          {green, 0.5f},
          {blue, 0.5f},
          {theme_colour{255, 255, 255, 255}, 1.0f},
        };
        std::vector<theme_gradient_stop> stops = sharp;
        const ImGuiWindow *window = nullptr;
        const std::function<void()> draw = [&] {
            window = frame.frame([&] {
                (void) gradient_stops("gradient", stops, {}, GRADIENT_BOUNDS);
            });
        };
        draw();
        const gradient_stops_parts parts = arrange_gradient_stops(GRADIENT_BOUNDS, frame.kit().tokens());
        const math::vec2 shared = gradient_handle(parts.bar, parts.handles, 0.5f, frame.kit().tokens()).centre();
        // The last vertex of a handle's fill in the handles' row, by draw order.
        const auto drawn_last = [&](const theme_colour &colour) {
            const ImDrawList &list = kit_test::window_draw_list(window);
            const ImU32 packed = IM_COL32(colour.r, colour.g, colour.b, colour.a);
            i64 last = -1;
            for (i64 index = 0; index < static_cast<i64>(list.VtxBuffer.Size); ++index) {
                const ImDrawVert &vertex = list.VtxBuffer[static_cast<int>(index)];
                const bool inRow = vertex.pos.y >= parts.handles.min.y && vertex.pos.y <= parts.handles.max.y;
                if (vertex.col == packed && inRow) {
                    last = index;
                }
            }
            return last;
        };
        // A press on the shared handle selects the stop it lands on, which comes on top.
        click(frame, shared, draw);
        draw();
        CHECK(frame.kit().record().text_of(recorded(frame, "##position")) == "0.50");
        CHECK(drawn_last(green) > drawn_last(blue));
        // Dragged right, the later stop (blue) leaves; the green stays.
        drag(frame, shared, shared + math::vec2(33.0f, 0.0f), draw);
        draw();
        CHECK(stops[1].position == 0.5f);
        CHECK(stops[2].position == doctest::Approx(0.6f).epsilon(1e-5));
        CHECK(stops[2].colour == blue);
        // Blue is the selected stop now, drawn over its neighbours.
        CHECK(frame.kit().record().text_of(recorded(frame, "##position")) == "0.60");
        // Together again, dragged left: the earlier stop (green) leaves.
        stops = sharp;
        draw();
        drag(frame, shared, shared - math::vec2(33.0f, 0.0f), draw);
        draw();
        CHECK(stops[1].position == doctest::Approx(0.4f).epsilon(1e-5));
        CHECK(stops[1].colour == green);
        CHECK(stops[2].position == 0.5f);
        // Selecting blue (at its place again) puts it on top of green.
        stops = sharp;
        draw();
        drag(frame, shared, shared + math::vec2(33.0f, 0.0f), draw);
        stops[2].position = 0.5f;
        draw();
        draw();
        CHECK(drawn_last(blue) > drawn_last(green));
    }

    TEST_CASE("regression - phase4a widgets-12 the checkerboard under a rounded colour is rounded as the colour is") {
        kit_test::kit_test_frame frame;
        const rect area = rect::at(math::vec2(40.0f, 40.0f), math::vec2(28.0f, 22.0f));
        const f32 radius = 4.0f;
        const ImGuiWindow *window = frame.frame([&] {
            paint_checkerboard(painter::window(), area, radius);
        });
        const ImDrawList &list = kit_test::window_draw_list(window);
        const ImU32 light = IM_COL32(CHECKER_LIGHT.r, CHECKER_LIGHT.g, CHECKER_LIGHT.b, CHECKER_LIGHT.a);
        const ImU32 dark = IM_COL32(CHECKER_DARK.r, CHECKER_DARK.g, CHECKER_DARK.b, CHECKER_DARK.a);
        usize checked = 0;
        usize darkSeen = 0;
        for (const ImDrawVert &vertex : list.VtxBuffer) {
            if (vertex.col != light && vertex.col != dark) {
                continue;
            }
            ++checked;
            darkSeen += vertex.col == dark ? 1 : 0;
            // Inside the rounded rectangle: no farther than the radius from its nearest corner circle's centre.
            const f32 x = std::clamp(vertex.pos.x, area.min.x + radius, area.max.x - radius);
            const f32 y = std::clamp(vertex.pos.y, area.min.y + radius, area.max.y - radius);
            const f32 distance = std::hypot(vertex.pos.x - x, vertex.pos.y - y);
            CAPTURE(vertex.pos.x);
            CAPTURE(vertex.pos.y);
            CHECK(distance <= radius + 0.01f);
        }
        CHECK(checked > 0);
        CHECK(darkSeen > 0);
        // Square (no radius): it fills the area to its corners.
        const ImGuiWindow *square = frame.frame([&] {
            paint_checkerboard(painter::window(), area);
        });
        CHECK(kit_test::vertex_bounds(kit_test::window_draw_list(square), CHECKER_LIGHT) == area);
    }
}

// Phase 4b: the area's handle inside the area, an HDR colour's chips and alpha strip at its hue

namespace {
    /// <summary>
    /// The bounds of the vertices of a draw list in exactly 'colour' whose position lies above 'below' (the area's
    /// band: the strips' handles lie under it); an empty rectangle when there are none.
    /// </summary>
    [[nodiscard]] rect vertices_above(const ImDrawList &list, const theme_colour &colour, f32 below) {
        const ImU32 packed = IM_COL32(colour.r, colour.g, colour.b, colour.a);
        bool any = false;
        rect found = {};
        for (const ImDrawVert &vertex : list.VtxBuffer) {
            if (vertex.col != packed || vertex.pos.y > below) {
                continue;
            }
            const math::vec2 point(vertex.pos.x, vertex.pos.y);
            const math::vec2 low(std::min(found.min.x, point.x), std::min(found.min.y, point.y));
            const math::vec2 high(std::max(found.max.x, point.x), std::max(found.max.y, point.y));
            found = any ? rect{low, high} : rect{point, point};
            any = true;
        }
        return found;
    }

    /// <summary>
    /// The vertices of a draw list inside 'area' (half a pixel around it) whose red, green and blue are those of
    /// 'colour', whatever their alpha (a gradient's ends differ in alpha alone).
    /// </summary>
    [[nodiscard]] usize rgb_vertices_in(const ImDrawList &list, const theme_colour &colour, const rect &area) {
        const ImU32 rgb = IM_COL32(colour.r, colour.g, colour.b, 0);
        usize count = 0;
        for (const ImDrawVert &vertex : list.VtxBuffer) {
            const bool inside = vertex.pos.x >= area.min.x - 0.5f && vertex.pos.x <= area.max.x + 0.5f &&
              vertex.pos.y >= area.min.y - 0.5f && vertex.pos.y <= area.max.y + 0.5f;
            count += inside && (vertex.col & ~IM_COL32_A_MASK) == rgb ? 1 : 0;
        }
        return count;
    }
}

TEST_SUITE("editor/kit/colour_picker") {
    TEST_CASE("regression - phase4b images-8 the area's handle stays inside the area at every corner") {
        // Centred on the area's edge, the handle rode half outside it at value 1 (over the caption above the picker in
        // the Widget gallery): its centre now travels the area inset by its outer radius.
        kit_test::kit_test_frame frame;
        theme_colour value = {};
        const colour_picker_parts parts = parts_at_100(true, false, true);
        const rect travel = handle_travel_at_100(parts.area);
        const theme_colour strong = frame.kit().tokens().colour(colour_token::STRONG);
        struct corner {
            theme_colour colour = {};
            math::vec2 centre = math::vec2(0.0f, 0.0f);
        };
        // Pure red (saturation and value 1), white (value 1, no saturation) and black (value 0).
        const std::array<corner, 3> corners = {{
            {theme_colour{255, 0, 0, 255}, math::vec2(travel.max.x, travel.min.y)},
            {theme_colour{255, 255, 255, 255}, math::vec2(travel.min.x, travel.min.y)},
            {theme_colour{0, 0, 0, 255}, math::vec2(travel.min.x, travel.max.y)},
        }};
        for (const corner &each : corners) {
            CAPTURE(each.centre.x);
            CAPTURE(each.centre.y);
            value = each.colour;
            const ImGuiWindow *window = nullptr;
            for (int round = 0; round < 2; ++round) {
                window = frame.frame([&] {
                    (void) colour_picker("picker", value, {}, rect::at(ORIGIN, math::vec2(1.0f, 1.0f)));
                });
            }
            const rect handle = vertices_above(kit_test::window_draw_list(window), strong, parts.area.max.y);
            REQUIRE_FALSE(handle.empty());
            CHECK(handle.min.x >= parts.area.min.x);
            CHECK(handle.max.x <= parts.area.max.x);
            CHECK(handle.min.y >= parts.area.min.y);
            CHECK(handle.max.y <= parts.area.max.y);
            // Centred on its corner of the travel.
            CHECK(handle.centre().x == doctest::Approx(each.centre.x).epsilon(0.01));
            CHECK(handle.centre().y == doctest::Approx(each.centre.y).epsilon(0.01));
        }
    }

    TEST_CASE("regression - phase4b images-3 an HDR colour's chips and alpha strip show its hue, never clamped") {
        // (2.4, 1.2, 0.36) is orange at intensity 2.4; each channel clamped showed it yellow (#ffff5c) beside the
        // orange area, so an intensity change read as a change of hue.
        kit_test::kit_test_frame frame;
        std::array<f32, 4> glow = {2.4f, 1.2f, 0.36f, 1.0f};
        colour_picker_props props = {};
        props.hdr = true;
        props.before = std::array<f32, 4>{2.4f, 1.2f, 0.36f, 1.0f};
        const ImGuiWindow *window = nullptr;
        for (int round = 0; round < 2; ++round) {
            window = frame.frame([&] {
                (void) colour_picker("glow", std::span<f32>(glow), props, rect::at(ORIGIN, math::vec2(1.0f, 1.0f)));
            });
        }
        const colour_picker_parts parts = parts_at_100(true, true, false);
        const ImDrawList &list = kit_test::window_draw_list(window);
        const theme_colour hue = {255, 128, 38, 255};
        const theme_colour clamped = {255, 255, 92, 255};
        CHECK(rgb_vertices_in(list, hue, parts.now) > 0);
        CHECK(rgb_vertices_in(list, clamped, parts.now) == 0);
        CHECK(rgb_vertices_in(list, hue, parts.before) > 0);
        CHECK(rgb_vertices_in(list, clamped, parts.before) == 0);
        // The alpha strip runs from the hue clear to the hue opaque.
        CHECK(rgb_vertices_in(list, hue, parts.alpha) > 0);
        CHECK(rgb_vertices_in(list, clamped, parts.alpha) == 0);
        // The value itself is untouched.
        CHECK(glow == std::array<f32, 4>{2.4f, 1.2f, 0.36f, 1.0f});
    }
}

TEST_SUITE("editor/kit/colour_picker") {
    TEST_CASE("gradient_stops - INVALID marks the bar's edge and the selected stop's fields in the error colour") {
        // A theme rule that reads the stops (a position outside 0 to 1, a colour the status text cannot be read on)
        // marks the editor holding them.
        kit_test::kit_test_frame frame;
        std::vector<theme_gradient_stop> stops = {
          {theme_colour{255, 0, 0, 255}, 0.0f},
          {theme_colour{0, 0, 255, 255}, 1.0f},
        };
        gradient_stops_props props = {};
        const rect bounds = rect::at(math::vec2(10.0f, 20.0f), math::vec2(340.0f, 61.0f));
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                (void) gradient_stops("gradient", stops, props, bounds);
            });
        };
        draw();
        CHECK(recorded(frame, "bar").line == colour_token::CONTROL_LINE);
        CHECK(recorded(frame, "colour").line != colour_token::ERR);
        CHECK(recorded(frame, "##position").line != colour_token::ERR);
        props.marks = field_mark_flags::INVALID;
        draw();
        CHECK(recorded(frame, "bar").line == colour_token::ERR);
        CHECK(recorded(frame, "colour").line == colour_token::ERR);
        CHECK(recorded(frame, "##position").line == colour_token::ERR);
        // The edge painted in the error colour.
        const theme_colour error = frame.kit().tokens().colour(colour_token::ERR);
        const ImGuiWindow *window = frame.frame([&] {
            (void) gradient_stops("gradient", stops, props, bounds);
        });
        CHECK(kit_test::count_vertices(kit_test::window_draw_list(window), error) > 0);
    }
}

// Phase 5: an HDR colour's intensity, the swatch's popup at the picker's width, the gradient handles on any theme

namespace {
    /// <summary>
    /// The last frame's label whose text is 'text'; nullptr when none.
    /// </summary>
    [[nodiscard]] const record_item *label_with(kit_test::kit_test_frame &frame, std::string_view text) {
        const frame_record &record = frame.kit().record();
        for (const record_item &item : record.items()) {
            if (item.kind == widget_kind::LABEL && record.text_of(item) == text) {
                return &item;
            }
        }
        return nullptr;
    }

    /// <summary>
    /// The open popup's window (the top of ImGui's popup stack); nullptr when none is open.
    /// </summary>
    [[nodiscard]] const ImGuiWindow *open_popup_window() {
        const ImGuiContext &context = *ImGui::GetCurrentContext();
        return context.OpenPopupStack.Size > 0 ? context.OpenPopupStack.back().Window : nullptr;
    }
}

TEST_SUITE("editor/kit/colour_picker") {
    TEST_CASE("regression - phase5 images D an HDR picker shows its intensity and a change of it beside its chips") {
        // The v11 images: (1, 0.5, 0.15) and (2.4, 1.2, 0.36) showed one chip, #ff8026, since the chips show an HDR
        // colour at its hue; only the channel numbers told them apart. An HDR picker has no hex, and its intensity
        // takes that place: "Intensity 2.4", and while it differs from the colour the edit began on, both.
        std::array<char, 64> buffer = {};
        CHECK(intensity_text(2.4f, std::nullopt, buffer) == "Intensity 2.4");
        CHECK(intensity_text(2.4f, 1.0f, buffer) == "Intensity 1 \xE2\x86\x92 2.4");
        CHECK(intensity_text(2.45f, 2.45f, buffer) == "Intensity 2.45");
        CHECK(intensity_text(1.0f, 1.0f, buffer) == "Intensity 1");
        CHECK(intensity_text(12.0f, 3.5f, buffer) == "Intensity 3.5 \xE2\x86\x92 12");
        // A change below the two decimals shown reads as no change: one number, never "2.4 -> 2.4".
        CHECK(intensity_text(2.403f, 2.4f, buffer) == "Intensity 2.4");
        CHECK(intensity_text(2.397f, 2.4f, buffer) == "Intensity 2.4");
        CHECK(intensity_text(2.41f, 2.4f, buffer) == "Intensity 2.4 \xE2\x86\x92 2.41");
        std::array<char, 12> small = {};
        CHECK(intensity_text(2.4f, 1.0f, small) == "Intensity 1");
        // The arrow goes with its number, never left at the end alone, and a number is never cut short.
        std::array<char, 18> tight = {};
        CHECK(intensity_text(2.4f, 1.0f, tight) == "Intensity 1");
        std::array<char, 11> shorter = {};
        CHECK(intensity_text(2.45f, std::nullopt, shorter) == "Intensity ");
        CHECK(hdr_intensity(std::array<f32, 3>{2.4f, 1.2f, 0.36f}) == 2.4f);
        CHECK(hdr_intensity(std::array<f32, 4>{0.5f, 0.2f, 0.1f, 1.0f}) == 1.0f);
        CHECK(hdr_intensity(std::array<f32, 3>{std::numeric_limits<f32>::infinity(), 2.0f, 1.0f}) == 2.0f);
        CHECK(hdr_intensity(std::array<f32, 4>{0.5f, 0.2f, 0.1f, 9.0f}) == 1.0f);

        // In the picker: in the hex's place, a muted BODY label.
        kit_test::kit_test_frame frame;
        std::array<f32, 4> glow = {2.4f, 1.2f, 0.36f, 1.0f};
        colour_picker_props props = {};
        props.hdr = true;
        props.before = std::array<f32, 4>{1.0f, 0.5f, 0.15f, 1.0f};
        const auto draw = [&] {
            for (int round = 0; round < 2; ++round) {
                (void) frame.frame([&] {
                    const rect bounds = rect::at(ORIGIN, math::vec2(1.0f, 1.0f));
                    (void) colour_picker("glow", std::span<f32>(glow), props, bounds);
                });
            }
        };
        draw();
        const colour_picker_parts parts = parts_at_100(true, true, false);
        CHECK(parts.hex.empty());
        REQUIRE_FALSE(parts.intensity.empty());
        const record_item *changed = label_with(frame, "Intensity 1 \xE2\x86\x92 2.4");
        REQUIRE(changed != nullptr);
        CHECK(changed->text == colour_token::MUTED);
        CHECK(changed->role == type_role::BODY);
        CHECK(parts.intensity.contains(changed->bounds.centre()));
        CHECK(frame.kit().record().find("##hex") == nullptr);
        // The same intensity as before: one number.
        props.before = std::array<f32, 4>{2.4f, 1.2f, 0.36f, 1.0f};
        draw();
        CHECK(label_with(frame, "Intensity 2.4") != nullptr);
        // A clamped float picker has its hex and no intensity.
        props.hdr = false;
        glow = {0.5f, 0.2f, 0.1f, 1.0f};
        draw();
        CHECK(frame.kit().record().find("##hex") != nullptr);
        for (const record_item &item : frame.kit().record().items()) {
            CHECK_FALSE(frame.kit().record().text_of(item).starts_with("Intensity"));
        }
        CHECK(parts_at_100(true, true, true).intensity.empty());
    }

    TEST_CASE("regression - phase5 images C a swatch's picker popup takes the picker's width, never a wide swatch's") {
        // The v11 images: from the Theme editor's 484 px colour rows the popup took the swatch's width around a 267 px
        // picker (120 to 162 px of empty popup); the inspector's 198 px swatch gave 275, the picker and its padding.
        kit_test::kit_test_frame frame(math::vec2(900.0f, 700.0f));
        std::array<f32, 2> widths = {};
        const std::array<f32, 2> swatches = {484.0f, 198.0f};
        for (usize index = 0; index < swatches.size(); ++index) {
            CAPTURE(swatches[index]);
            theme_colour value = {0x4c, 0x8d, 0xff, 0xff};
            const rect bounds = rect::at(ORIGIN, math::vec2(swatches[index], 22.0f));
            const std::string key = std::format("swatch{}", index);
            const std::function<void()> body = [&] {
                (void) colour_swatch(key, value, {}, bounds);
            };
            (void) frame.frame(body);
            ImGui::ActivateItemByID(recorded(frame, key).id);
            for (int round = 0; round < 3; ++round) {
                (void) frame.frame(body);
            }
            const ImGuiWindow *popup = open_popup_window();
            REQUIRE(popup != nullptr);
            widths[index] = popup->Size.x;
            const record_item *picker = nullptr;
            for (const record_item &item : frame.kit().record().items()) {
                picker = item.kind == widget_kind::COLOUR_PICKER ? &item : picker;
            }
            REQUIRE(picker != nullptr);
            // The popup's padding (POPUP_PADDING) on each side of the picker, no more.
            const f32 padding = popup_px(POPUP_PADDING, frame.kit().tokens());
            CHECK(popup->Size.x == doctest::Approx(picker->bounds.width() + padding * 2.0f));
            ImGui::ClosePopupToLevel(0, false);
            (void) frame.frame(body);
            REQUIRE(open_popup_window() == nullptr);
        }
        CHECK(widths[0] == doctest::Approx(widths[1]));
        CHECK(widths[0] < 300.0f);
        // A dropdown's menu still takes at least its opener's width.
        CHECK(popup_menu_props{}.openerWidth);
    }

    TEST_CASE("regression - phase5 review the selected gradient stop keeps a handle's colour, its mark outside") {
        // The selected stop's mark (OVERLINE of the accent and a line of panel) was drawn inside its 10 x 10 handle,
        // leaving 4 x 4 px of the stop's colour at 100 %, the stop being edited. The accent goes outside the handle
        // now, the panel line inside it: 8 x 8 px of colour, as an unselected handle shows.
        kit_test::kit_test_frame frame;
        for (const std::string_view name : {"Midnight", "High contrast"}) {
            CAPTURE(name);
            frame.kit().apply_theme(kit_test::builtin(name), 1.0f);
            const token_set &tokens = frame.kit().tokens();
            const theme_colour green{0x22, 0xaa, 0x44, 255};
            std::vector<theme_gradient_stop> stops = {
              {green, 0.0f},
              {theme_colour{0xdd, 0x33, 0x22, 255}, 1.0f},
            };
            const std::function<void()> draw = [&] {
                (void) frame.frame([&] {
                    (void) gradient_stops("gradient", stops, {}, GRADIENT_BOUNDS);
                });
            };
            draw();
            draw();
            click(frame, handle_item(frame, 0).bounds.centre(), draw);
            frame.set_mouse(math::vec2(600.0f, 500.0f), false);
            draw();
            draw();
            const record_item chosen = handle_item(frame, 0);
            REQUIRE(chosen.line == colour_token::ACCENT);
            const testing::soft_raster raster = kit_test::rasterise_last_frame(frame);
            const auto count_in = [&raster](const rect &area, const theme_colour &colour) {
                usize count = 0;
                for (u32 y = static_cast<u32>(area.min.y); y < static_cast<u32>(area.max.y); ++y) {
                    for (u32 x = static_cast<u32>(area.min.x); x < static_cast<u32>(area.max.x); ++x) {
                        const core::rgba8 pixel = raster.pixel(x, y);
                        count += std::abs(pixel.r - colour.r) <= 2 && std::abs(pixel.g - colour.g) <= 2 &&
                            std::abs(pixel.b - colour.b) <= 2 ? 1 : 0;
                    }
                }
                return count;
            };
            // At least the earlier 6 x 6 px of the stop's own colour, and as much as the unselected handle shows.
            const usize own = count_in(chosen.bounds, green);
            CHECK(own >= 36);
            const record_item other = handle_item(frame, 1);
            CHECK(own == count_in(other.bounds, theme_colour{0xdd, 0x33, 0x22, 255}));
            // The accent around the handle, outside it.
            const f32 edge = tokens.px(metric::OVERLINE);
            const rect ring = chosen.bounds.inset(-edge);
            const usize outside = count_in(ring, tokens.colour(colour_token::ACCENT)) -
              count_in(chosen.bounds, tokens.colour(colour_token::ACCENT));
            CHECK(outside > 20);
        }
    }

    TEST_CASE("regression - phase5 images E a gradient handle reads on the panel, the selected one marked always") {
        // The v11 images: handles had a controlLine edge at 1.45 to 1.66:1 against the panel, so a dark stop's handle
        // vanished (Midnight's #121418), and in High contrast a selected stop the colour of the accent showed no mark,
        // its accent edge on an accent fill. A handle's edge is muted now; the selected one's is the accent, OVERLINE
        // thick, with a line of panel between it and the stop's colour.
        kit_test::kit_test_frame frame;
        for (const std::string_view name : kit_test::builtin_theme_names()) {
            CAPTURE(name);
            frame.kit().apply_theme(kit_test::builtin(name), 1.0f);
            const token_set &tokens = frame.kit().tokens();
            const theme_colour accent = tokens.colour(colour_token::ACCENT);
            const theme_colour panel = tokens.colour(colour_token::PANEL);
            std::vector<theme_gradient_stop> stops = {
              {theme_colour{0x12, 0x14, 0x18, 255}, 0.0f},
              {accent, 1.0f},
            };
            const std::function<void()> draw = [&] {
                (void) frame.frame([&] {
                    (void) gradient_stops("gradient", stops, {}, GRADIENT_BOUNDS);
                });
            };
            draw();
            draw();
            // The accent-coloured stop selected.
            click(frame, handle_item(frame, 1).bounds.centre(), draw);
            frame.set_mouse(math::vec2(600.0f, 500.0f), false);
            draw();
            const ImGuiWindow *window = frame.frame([&] {
                (void) gradient_stops("gradient", stops, {}, GRADIENT_BOUNDS);
            });
            const ImDrawList &list = kit_test::window_draw_list(window);
            const record_item dark = handle_item(frame, 0);
            const record_item chosen = handle_item(frame, 1);
            // The dark stop's edge, muted, reads on the panel as a graphic does (3:1).
            CHECK(dark.line == colour_token::MUTED);
            CHECK(theme_contrast_ratio(tokens.colour(colour_token::MUTED), panel) >= MIN_ICON_CONTRAST);
            CHECK(rgb_vertices_in(list, tokens.colour(colour_token::MUTED), dark.bounds) > 0);
            // The selected one: the accent edge and, inside it, panel between the edge and the accent-coloured stop
            // (the edge outside the handle, the panel line inside it).
            CHECK(chosen.line == colour_token::ACCENT);
            CHECK(rgb_vertices_in(list, accent, chosen.bounds) > 0);
            CHECK(rgb_vertices_in(list, panel, chosen.bounds.inset(1.0f, 1.0f)) > 0);
            CHECK(theme_colour_difference(panel, accent) >= MIN_STATE_STEP);
        }
    }
}
