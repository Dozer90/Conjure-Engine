#include "conjure/testing/doctest.h"

#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/assert_capture.h"

#include "kit/support/kit_test_support.h"

#include "conjure/core/math.h"
#include "conjure/core/types.h"
#include "conjure/editor/kit/controls.h"
#include "conjure/editor/kit/fields.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/paint.h"
#include "conjure/editor/kit/record.h"
#include "conjure/editor/kit/widget.h"
#include "conjure/platform/key.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <array>
#include <string>
#include <string_view>
#include <utility>

// widget.h (docs/design/04b_editor_widget_kit.md 3.16.1, 3.16.4): widget_scope's registration, behaviour and record,
// the id and disabled scopes, the stock-item counter's view of kit and stock items, and the measure and draw pattern
// through submit().

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::kit;

namespace swatch_widget {

    /// <summary>
    /// A small widget written the way modules write theirs: props, a pure measure and a draw through the scope.
    /// </summary>
    struct swatch_props {
        colour_token colour = colour_token::ACCENT;
        std::string_view label = {};
    };

    [[nodiscard]] math::vec2 measure(const swatch_props &props, const text_metrics &metrics) {
        const math::vec2 text = metrics.measure(type_role::BODY, props.label);
        return math::vec2(22.0f + 6.0f + text.x, 22.0f);
    }

    bool draw(widget_scope &scope, const swatch_props &props) {
        const painter paint = scope.paint();
        const rect box = rect::at(scope.bounds().min, math::vec2(22.0f, 22.0f));
        paint.fill(box, props.colour, scope.tokens().px(metric::RADIUS_FIELD));
        paint.text_in(type_role::BODY, rect{math::vec2(box.max.x + 6.0f, box.min.y), scope.bounds().max},
          colour_token::BODY_TEXT, props.label);
        scope.describe(props.colour, colour_token::CLEAR, colour_token::BODY_TEXT, type_role::BODY);
        return scope.pressed();
    }

    bool swatch(std::string_view key, const swatch_props &props) {
        widget_options options = {};
        options.kind = widget_kind::COLOUR_SWATCH;
        return submit(key, props, options);
    }
}

TEST_SUITE("editor/kit/widget") {
    TEST_CASE("widget_scope - takes its rectangle at the layout cursor, hashes its key like ImGui and records itself") {
        kit_test::kit_test_frame frame;
        kit_context &kit = frame.kit();
        u32 expectedId = 0;
        u32 scopeId = 0;
        math::vec2 cursorAfter(0.0f, 0.0f);
        (void) frame.frame([&] {
            ImGui::SetCursorScreenPos(ImVec2(10.0f, 20.0f));
            CHECK(layout_cursor() == math::vec2(10.0f, 20.0f));
            expectedId = ImGui::GetID("play");
            {
                const widget_scope scope("play", math::vec2(34.0f, 26.0f), widget_options{widget_kind::ICON_BUTTON});
                scopeId = scope.id();
                CHECK(scope.bounds() == rect::at(math::vec2(10.0f, 20.0f), math::vec2(34.0f, 26.0f)));
                CHECK(scope.kind() == widget_kind::ICON_BUTTON);
                CHECK(scope.visible());
                CHECK_FALSE(scope.hovered());
                CHECK(scope.record_index() == 0);
                CHECK(widget_id("play") == scope.id());
            }
            cursorAfter = layout_cursor();
            CHECK(available_width() > 0.0f);
        });
        CHECK(scopeId == expectedId);
        // ItemSize moved the cursor to the next line below the widget.
        CHECK(cursorAfter.y == doctest::Approx(46.0f));
        REQUIRE(kit.record().items().size() == 1);
        const record_item &item = kit.record().items()[0];
        CHECK(kit.record().key_of(item) == "play");
        CHECK(item.id == expectedId);
        CHECK(item.kind == widget_kind::ICON_BUTTON);
        CHECK(item.has(item_state_flags::VISIBLE));
        CHECK(item.has(item_state_flags::INTERACTIVE));
    }

    TEST_CASE("widget_scope - at an explicit rectangle, describing the tokens it drew with") {
        kit_test::kit_test_frame frame;
        kit_context &kit = frame.kit();
        (void) frame.frame([&] {
            widget_scope scope("field", rect::at(math::vec2(106.0f, 40.0f), math::vec2(198.0f, 22.0f)));
            scope.describe(colour_token::SUNKEN, colour_token::CONTROL_LINE, colour_token::STRONG, type_role::MONO);
            CHECK(&scope.kit() == &kit);
            CHECK(&scope.tokens() == &kit.tokens());
        });
        const record_item *field = kit.record().find("field");
        REQUIRE(field != nullptr);
        CHECK(field->bounds == rect::at(math::vec2(106.0f, 40.0f), math::vec2(198.0f, 22.0f)));
        CHECK(field->fill == colour_token::SUNKEN);
        CHECK(field->line == colour_token::CONTROL_LINE);
        CHECK(field->text == colour_token::STRONG);
        CHECK(field->role == type_role::MONO);
    }

    TEST_CASE("widget_scope - hover, hold and press follow the mouse, on release by default and on click when asked") {
        kit_test::kit_test_frame frame;
        kit_context &kit = frame.kit();
        const rect bounds = rect::at(math::vec2(50.0f, 50.0f), math::vec2(80.0f, 26.0f));
        bool hovered = false;
        bool held = false;
        bool pressed = false;
        bool clickPressed = false;
        const auto draw = [&] {
            (void) frame.frame([&] {
                const widget_scope button("button", bounds);
                hovered = button.hovered();
                held = button.held();
                pressed = button.pressed();
                widget_options onClick = {};
                onClick.pressOnClick = true;
                const widget_scope clicker("clicker", rect::at(math::vec2(50.0f, 100.0f), math::vec2(80.0f, 26.0f)),
                  onClick);
                clickPressed = clicker.pressed();
            });
        };
        // The window exists from the first frame on, and ImGui hovers items of the windows of the last frame.
        frame.set_mouse(math::vec2(60.0f, 60.0f), false);
        draw();
        draw();
        CHECK(hovered);
        CHECK_FALSE(held);
        CHECK(kit.record().find("button")->has(item_state_flags::HOVERED));
        frame.set_mouse(math::vec2(60.0f, 60.0f), true);
        draw();
        CHECK(held);
        CHECK_FALSE(pressed);
        frame.set_mouse(math::vec2(60.0f, 60.0f), false);
        draw();
        CHECK(pressed);
        CHECK(kit.record().find("button")->has(item_state_flags::PRESSED));
        frame.set_mouse(math::vec2(60.0f, 110.0f), false);
        draw();
        frame.set_mouse(math::vec2(60.0f, 110.0f), true);
        draw();
        CHECK(clickPressed);
        frame.set_mouse(math::vec2(60.0f, 110.0f), false);
        draw();
        CHECK_FALSE(clickPressed);
    }

    TEST_CASE("widget_scope - a passive widget reports hover without behaviour, a clipped one is not visible") {
        kit_test::kit_test_frame frame;
        kit_context &kit = frame.kit();
        frame.set_mouse(math::vec2(15.0f, 15.0f), false);
        (void) frame.frame([] {});
        (void) frame.frame([&] {
            widget_options passive = {};
            passive.kind = widget_kind::LABEL;
            passive.interactive = false;
            const widget_scope label("", rect::at(math::vec2(10.0f, 10.0f), math::vec2(40.0f, 20.0f)), passive);
            CHECK(label.id() == 0);
            CHECK(label.hovered());
            CHECK_FALSE(label.pressed());
            const widget_scope hidden("hidden", rect::at(math::vec2(10.0f, 5000.0f), math::vec2(40.0f, 20.0f)));
            CHECK_FALSE(hidden.visible());
            CHECK_FALSE(hidden.hovered());
        });
        const record_item &label = kit.record().items()[0];
        CHECK_FALSE(label.has(item_state_flags::INTERACTIVE));
        CHECK(label.has(item_state_flags::HOVERED));
        CHECK_FALSE(kit.record().find("hidden")->has(item_state_flags::VISIBLE));
    }

    TEST_CASE("widget_scope - an interactive widget without a key asserts") {
        kit_test::kit_test_frame frame;
        (void) frame.frame([] {
            CONJURE_CHECK_ASSERTS(const widget_scope scope("", math::vec2(10.0f, 10.0f)));
        });
    }

    TEST_CASE("widget_scope - the focus flag follows ImGui's navigation cursor") {
        kit_test::kit_test_frame frame;
        u32 id = 0;
        bool focused = false;
        (void) frame.frame([&] {
            id = widget_id("focusable");
            focused = widget_scope("focusable", math::vec2(40.0f, 20.0f)).focused();
        });
        CHECK_FALSE(focused);
        ImGuiContext &context = *ImGui::GetCurrentContext();
        (void) frame.frame([&] {
            context.NavId = id;
            context.NavCursorVisible = true;
            focused = widget_scope("focusable", math::vec2(40.0f, 20.0f)).focused();
        });
        CHECK(focused);
    }

    TEST_CASE("disabled_scope - disables the widgets inside without ImGui's dimming") {
        kit_test::kit_test_frame frame;
        kit_context &kit = frame.kit();
        const rect bounds = rect::at(math::vec2(50.0f, 50.0f), math::vec2(80.0f, 26.0f));
        bool pressed = false;
        const auto draw = [&] {
            (void) frame.frame([&] {
                CHECK_FALSE(is_disabled());
                const disabled_scope disabled(true);
                CHECK(is_disabled());
                CHECK(ImGui::GetStyle().Alpha == 1.0f);
                const widget_scope button("button", bounds);
                CHECK(button.disabled());
                pressed = button.pressed();
            });
        };
        frame.set_mouse(math::vec2(60.0f, 60.0f), false);
        draw();
        frame.set_mouse(math::vec2(60.0f, 60.0f), true);
        draw();
        frame.set_mouse(math::vec2(60.0f, 60.0f), false);
        draw();
        CHECK_FALSE(pressed);
        CHECK(kit.record().find("button")->has(item_state_flags::DISABLED));
        // An enabled scope changes nothing.
        (void) frame.frame([] {
            const disabled_scope enabled(false);
            CHECK_FALSE(is_disabled());
        });
    }

    TEST_CASE("id_scope - keys and indices give widgets of the same key distinct ids") {
        kit_test::kit_test_frame frame;
        (void) frame.frame([] {
            const u32 plain = widget_id("row");
            u32 keyed = 0;
            u32 first = 0;
            u32 second = 0;
            u32 large = 0;
            {
                const id_scope scope("hierarchy");
                keyed = widget_id("row");
            }
            {
                const id_scope scope(u64{1});
                first = widget_id("row");
            }
            {
                const id_scope scope(u64{2});
                second = widget_id("row");
            }
            {
                const id_scope scope(u64{1} << 40);
                large = widget_id("row");
            }
            CHECK(widget_id("row") == plain);
            CHECK(keyed != plain);
            CHECK(first != second);
            CHECK(first != plain);
            CHECK(large != first);
            // A field's id is its hidden label's.
            CHECK(field_id("name") == ImGui::GetID("##name"));
        });
    }

    TEST_CASE("kit_probe_scope - kit widgets are kit items, stock widgets count, windows never do [kit_conformance]") {
        kit_test::kit_test_frame frame;
        (void) frame.frame([] {});
        kit_test::kit_probe_scope probe;
        (void) frame.frame([] {
            const widget_scope kitButton("kit", math::vec2(40.0f, 20.0f));
            (void) ImGui::Button("Stock button");
            ImGui::TextUnformatted("stock text has no id, so the counter cannot see it");
            bool checked = true;
            (void) ImGui::Checkbox("Stock checkbox", &checked);
        });
        CHECK(probe.stock_items() == 2);
        REQUIRE(probe.stock_labels().size() == 2);
        CHECK(probe.stock_labels()[0] == "Stock button");
        CHECK(probe.stock_labels()[1] == "Stock checkbox");
        CHECK(probe.kit_items() == 1);
        CHECK(probe.window_events() > 0);
        CHECK(probe.item_adds() >= 3);
        probe.reset();
        (void) frame.frame([] {
            const widget_scope only("kit", math::vec2(40.0f, 20.0f));
        });
        CHECK(probe.stock_items() == 0);
        CHECK(probe.kit_items() == 1);
    }

    TEST_CASE("regression - linux port 4 kit_test_frame::frame() calls its body in place, so it adds no allocation") {
        // The kit's cases check that steady frames allocate nothing, so the harness must add no allocation of its own.
        // This closure is 136 bytes, more than any std::function holds inline (16 bytes on libstdc++ and libc++, 48
        // on MSVC), so a frame() that wrapped its body in one would allocate here on every platform. The sparkline
        // case allocated on Linux alone: its 24-byte body fits MSVC's buffer but not libstdc++'s.
        kit_test::kit_test_frame frame;
        const std::array<u64, 16> captured = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
        u64 sum = 0;
        const auto body = [captured, &sum] {
            for (const u64 value : captured) {
                sum += value;
            }
        };
        (void) frame.frame(body);
        (void) frame.frame(body);
        CONJURE_CHECK_NO_ALLOCATIONS((void) frame.frame(body));
        CHECK(sum == 3u * 136u);
    }

    TEST_CASE("field_id - the id of the hidden label, and asking for it allocates nothing") {
        // The Console asks for its two fields' ids in every frame. The key is longer than a string holds inline.
        kit_test::kit_test_frame frame;
        constexpr std::string_view KEY = "a_field_key_longer_than_a_string_holds_inline";
        u32 id = 0;
        u32 expected = 0;
        const auto body = [&] {
            CONJURE_CHECK_NO_ALLOCATIONS(id = field_id(KEY));
            expected = widget_id("##a_field_key_longer_than_a_string_holds_inline");
        };
        (void) frame.frame(body);
        CHECK(id != 0);
        CHECK(id == expected);
    }

    TEST_CASE("submit - measures with the kit's metrics, takes the slot, draws and returns the widget's reply") {
        // The pure half: the size from fixed metrics, no ImGui.
        const fixed_text_metrics metrics;
        const swatch_widget::swatch_props props = {colour_token::PERSIST, "Colour"};
        CHECK(swatch_widget::measure(props, metrics) == math::vec2(28.0f + 6.0f * 12.0f * 0.6f, 22.0f));

        kit_test::kit_test_frame frame;
        kit_context &kit = frame.kit();
        kit.set_metrics(&metrics);
        bool pressed = false;
        const auto draw = [&] {
            (void) frame.frame([&] {
                ImGui::SetCursorScreenPos(ImVec2(100.0f, 100.0f));
                pressed = swatch_widget::swatch("colour", props);
            });
        };
        frame.set_mouse(math::vec2(105.0f, 105.0f), false);
        draw();
        draw();
        const record_item *item = kit.record().find("colour");
        REQUIRE(item != nullptr);
        CHECK(item->kind == widget_kind::COLOUR_SWATCH);
        CHECK(item->bounds.size() == swatch_widget::measure(props, metrics));
        CHECK(item->fill == colour_token::PERSIST);
        CHECK(kit.record().text_of(*item) == "Colour");
        frame.set_mouse(math::vec2(105.0f, 105.0f), true);
        draw();
        frame.set_mouse(math::vec2(105.0f, 105.0f), false);
        draw();
        CHECK(pressed);
        kit.set_metrics(nullptr);
    }

    TEST_CASE("layout_host - a measured widget goes where the current host puts it, a given rectangle stays") {
        // A host that stacks its widgets downwards from (300, 10), two pixels apart.
        class column_host final : public layout_host {
            public:
                f32 next = 10.0f;
                usize asked = 0;

            public:
                rect place(const math::vec2 &size) override {
                    ++asked;
                    const rect placed = rect::at(math::vec2(300.0f, next), size);
                    next += size.y + 2.0f;
                    return placed;
                }
        };
        kit_test::kit_test_frame frame;
        kit_context &kit = frame.kit();
        column_host host;
        (void) frame.frame([&] {
            kit.set_host(&host);
            CHECK(kit.host() == &host);
            const widget_scope first("first", math::vec2(40.0f, 20.0f));
            const widget_scope second("second", math::vec2(30.0f, 10.0f));
            const widget_scope given("given", rect::at(math::vec2(5.0f, 5.0f), math::vec2(10.0f, 10.0f)));
            kit.set_host(nullptr);
        });
        CHECK(host.asked == 2);
        CHECK(kit.record().find("first")->bounds == rect::at(math::vec2(300.0f, 10.0f), math::vec2(40.0f, 20.0f)));
        CHECK(kit.record().find("second")->bounds == rect::at(math::vec2(300.0f, 32.0f), math::vec2(30.0f, 10.0f)));
        CHECK(kit.record().find("given")->bounds == rect::at(math::vec2(5.0f, 5.0f), math::vec2(10.0f, 10.0f)));
    }

    TEST_CASE("state_preview_scope - shows hovered, held and focused looks without the state, nested, never disabled") {
        kit_test::kit_test_frame frame;
        kit_context &kit = frame.kit();
        (void) frame.frame([&] {
            CHECK(kit.preview_look() == item_state_flags::NONE);
            {
                const state_preview_scope hovered(item_state_flags::HOVERED | item_state_flags::DISABLED);
                // Only the previewable states are taken.
                CHECK(kit.preview_look() == item_state_flags::HOVERED);
                const widget_scope button("button", math::vec2(40.0f, 20.0f));
                CHECK(button.shows(item_state_flags::HOVERED));
                CHECK_FALSE(button.hovered());
                CHECK_FALSE(button.shows(item_state_flags::HELD));
                {
                    const state_preview_scope held(item_state_flags::HELD | item_state_flags::FOCUSED);
                    CHECK(kit.preview_look() == PREVIEWABLE_STATES);
                    const widget_scope inner("inner", math::vec2(40.0f, 20.0f));
                    CHECK(inner.look() == (item_state_flags::INTERACTIVE | item_state_flags::VISIBLE |
                      PREVIEWABLE_STATES));
                    CHECK_FALSE(inner.focused());
                }
                CHECK(kit.preview_look() == item_state_flags::HOVERED);
                const disabled_scope disabled(true);
                const widget_scope off("off", math::vec2(40.0f, 20.0f));
                CHECK_FALSE(off.shows(item_state_flags::HOVERED));
                // A clipped widget is drawn in no state.
                const widget_scope hidden("hidden", rect::at(math::vec2(0.0f, 5000.0f), math::vec2(10.0f, 10.0f)));
                CHECK_FALSE(hidden.shows(item_state_flags::HOVERED));
            }
            CHECK(kit.preview_look() == item_state_flags::NONE);
        });
        // The record keeps the real state.
        CHECK_FALSE(kit.record().find("button")->has(item_state_flags::HOVERED));
    }

    TEST_CASE("save_layout_state and layout_guard - parts at given rectangles leave the cursor to the frame") {
        kit_test::kit_test_frame frame;
        math::vec2 afterFrame(0.0f, 0.0f);
        math::vec2 afterParts(0.0f, 0.0f);
        layout_state saved = {};
        (void) frame.frame([&] {
            ImGui::SetCursorScreenPos(ImVec2(20.0f, 20.0f));
            {
                const widget_scope frameScope("composite", math::vec2(100.0f, 22.0f), widget_options{});
                afterFrame = layout_cursor();
                saved = save_layout_state();
                const layout_guard layout;
                const widget_scope part("part", rect::at(math::vec2(400.0f, 300.0f), math::vec2(10.0f, 10.0f)));
                CHECK(layout_cursor() != afterFrame);
            }
            afterParts = layout_cursor();
            CHECK(save_layout_state() == saved);
            // A state can be put back by hand too.
            const widget_scope moved("moved", rect::at(math::vec2(500.0f, 500.0f), math::vec2(10.0f, 10.0f)));
            restore_layout_state(saved);
            CHECK(layout_cursor() == afterFrame);
        });
        CHECK(afterFrame == math::vec2(0.0f, 42.0f));
        CHECK(afterParts == afterFrame);
        CHECK_FALSE(saved.setPosition);
    }

    TEST_CASE("widget_options - a passive frame that is not hoverable never takes the hover from its parts") {
        kit_test::kit_test_frame frame;
        kit_context &kit = frame.kit();
        const auto draw = [&] {
            (void) frame.frame([&] {
                widget_options options = {};
                options.interactive = false;
                options.hoverable = false;
                options.focusable = false;
                const widget_scope outer("outer", rect::at(math::vec2(10.0f, 10.0f), math::vec2(100.0f, 30.0f)),
                  options);
                const widget_scope inner("inner", rect::at(math::vec2(20.0f, 15.0f), math::vec2(30.0f, 20.0f)));
            });
        };
        frame.set_mouse(math::vec2(30.0f, 25.0f), false);
        draw();
        draw();
        CHECK_FALSE(kit.record().find("outer")->has(item_state_flags::HOVERED));
        CHECK(kit.record().find("inner")->has(item_state_flags::HOVERED));
    }

    TEST_CASE("require_kit - returns the current kit context") {
        CHECK(current() == nullptr);
        kit_context kit;
        set_current(&kit);
        CHECK(&require_kit() == &kit);
        set_current(nullptr);
    }

    TEST_CASE("widget_scope - paint() reads the window's draw list without marking the window written") {
        kit_test::kit_test_frame frame;
        bool written = true;
        bool sameList = false;
        (void) frame.frame([&] {
            const widget_scope scope("painted", math::vec2(40.0f, 20.0f));
            ImGuiWindow *window = ImGui::GetCurrentWindowRead();
            window->WriteAccessed = false;
            const painter paint = scope.paint();
            sameList = paint.draw_list() == window->DrawList;
            written = window->WriteAccessed;
        });
        CHECK(sameList);
        CHECK_FALSE(written);
    }

    TEST_CASE("widget_options - repeat presses again while held, at ImGui's key-repeat rate") {
        kit_test::kit_test_frame frame;
        u32 repeatPresses = 0;
        u32 plainPresses = 0;
        const auto draw = [&] {
            (void) frame.frame([&] {
                widget_options repeating = {};
                repeating.repeat = true;
                const rect upper = rect::at(math::vec2(10.0f, 10.0f), math::vec2(40.0f, 20.0f));
                const rect lower = rect::at(math::vec2(10.0f, 50.0f), math::vec2(40.0f, 20.0f));
                repeatPresses += widget_scope("repeat", upper, repeating).pressed() ? 1u : 0u;
                plainPresses += widget_scope("plain", lower).pressed() ? 1u : 0u;
            });
        };
        // Held for 40 frames of 1/60 s: well past ImGui's key-repeat delay (0.275 s), at a 0.05 s rate.
        const auto hold = [&](const math::vec2 &position) {
            frame.set_mouse(position, false);
            draw();
            draw();
            frame.set_mouse(position, true);
            for (i32 index = 0; index < 40; ++index) {
                draw();
            }
            frame.set_mouse(position, false);
            draw();
        };
        hold(math::vec2(20.0f, 20.0f));
        // Pressed when the button goes down, then again and again while it stays down.
        CHECK(repeatPresses >= 4);
        CHECK(plainPresses == 0);
        // Without repeat, held is only held: one press, on the release.
        hold(math::vec2(20.0f, 60.0f));
        CHECK(plainPresses == 1);
    }

    TEST_CASE("widget_options - keyboard navigation skips a widget that is not focusable") {
        kit_test::kit_test_frame frame;
        kit_context &kit = frame.kit();
        ImGuiContext &context = *ImGui::GetCurrentContext();
        context.IO.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        bool focusWindow = true;
        const auto draw = [&] {
            (void) frame.frame([&] {
                if (focusWindow) {
                    ImGui::FocusWindow(ImGui::GetCurrentWindowRead());
                    focusWindow = false;
                }
                widget_options unfocusable = {};
                unfocusable.focusable = false;
                const widget_scope skipped("skipped", rect::at(math::vec2(10.0f, 10.0f), math::vec2(40.0f, 20.0f)),
                  unfocusable);
                const widget_scope taken("taken", rect::at(math::vec2(10.0f, 50.0f), math::vec2(40.0f, 20.0f)));
            });
        };
        draw();
        draw();
        // Tab focuses the first widget navigation may stop at: the second one.
        kit_test::key(ImGuiKey_Tab, true);
        draw();
        kit_test::key(ImGuiKey_Tab, false);
        draw();
        draw();
        CHECK(context.NavId == kit.record().find("taken")->id);
        CHECK(kit.record().find("taken")->has(item_state_flags::FOCUSED));
        CHECK_FALSE(kit.record().find("skipped")->has(item_state_flags::FOCUSED));
    }

    TEST_CASE("widget_options - allowOverlap lets a later widget take the hover, passive or interactive") {
        kit_test::kit_test_frame frame;
        kit_context &kit = frame.kit();
        bool interactive = false;
        SUBCASE("passive") {
            interactive = false;
        }
        SUBCASE("interactive") {
            interactive = true;
        }
        const auto draw = [&] {
            (void) frame.frame([&] {
                widget_options header = {};
                header.interactive = interactive;
                header.allowOverlap = true;
                const widget_scope under("header", rect::at(math::vec2(10.0f, 10.0f), math::vec2(200.0f, 30.0f)),
                  header);
                const widget_scope over("action", rect::at(math::vec2(150.0f, 15.0f), math::vec2(20.0f, 20.0f)));
            });
        };
        // Over both: the action drawn later takes the hover (one frame later, as ImGui defers it).
        frame.set_mouse(math::vec2(160.0f, 25.0f), false);
        draw();
        draw();
        draw();
        CHECK(kit.record().find("action")->has(item_state_flags::HOVERED));
        CHECK_FALSE(kit.record().find("header")->has(item_state_flags::HOVERED));
        // Over the header alone: it keeps its own hover.
        frame.set_mouse(math::vec2(30.0f, 25.0f), false);
        draw();
        draw();
        draw();
        CHECK(kit.record().find("header")->has(item_state_flags::HOVERED));
        CHECK_FALSE(kit.record().find("action")->has(item_state_flags::HOVERED));
    }

    TEST_CASE("regression - widget-core-1 an empty key neither crashes nor reads past its view") {
        kit_test::kit_test_frame frame;
        (void) frame.frame([] {
            // An empty view into "abc": a zero-terminated read would hash "abc".
            const std::string_view unterminated("abc", 0);
            CHECK(widget_id(std::string_view{}) == 0);
            CHECK(widget_id(unterminated) == 0);
            widget_options passive = {};
            passive.interactive = false;
            CHECK(widget_scope(unterminated, math::vec2(10.0f, 10.0f), passive).id() == widget_id(unterminated));

            // An empty id_scope asserts and pushes the current seed, as ImGui's empty label does: ids inside stay.
            const u32 outside = widget_id("row");
            u32 inside = 0;
            u32 insideNull = 0;
            {
                const testing::expect_assert expected = {};
                {
                    const id_scope scope(unterminated);
                    inside = widget_id("row");
                }
                {
                    const id_scope scope{std::string_view{}};
                    insideNull = widget_id("row");
                }
                CHECK(expected.count() == 2);
            }
            CHECK(inside == outside);
            CHECK(insideNull == outside);

            // The composites push their key with an id_scope: an empty key asserts there once, instead of crashing.
            const std::array<segment_item, 2> items = {segment_item{.label = "A"}, segment_item{.label = "B"}};
            CONJURE_CHECK_ASSERTS((void) segmented(std::string_view{}, segmented_props{.items = items}));
            std::array<f32, 3> values = {1.0f, 2.0f, 3.0f};
            CONJURE_CHECK_ASSERTS((void) vector_field(std::string_view{}, values));
            std::string name = "Brick";
            CONJURE_CHECK_ASSERTS((void) asset_slot(std::string_view{}, name));
        });
    }

    TEST_CASE("regression - widget-core-3 a disabled widget is pressed neither by keyboard navigation nor by id") {
        kit_test::kit_test_frame frame;
        kit_context &kit = frame.kit();
        ImGuiContext &context = *ImGui::GetCurrentContext();
        context.IO.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        const rect bounds = rect::at(math::vec2(50.0f, 50.0f), math::vec2(80.0f, 26.0f));
        bool disabled = false;
        bool focus = false;
        u32 id = 0;
        u32 hoveredId = 0;
        bool pressed = false;
        bool held = false;
        bool hovered = false;
        const auto draw = [&] {
            (void) frame.frame([&] {
                const disabled_scope off(disabled);
                const widget_scope button("button", bounds);
                id = button.id();
                hoveredId = context.HoveredId;
                pressed = button.pressed();
                held = button.held();
                hovered = button.hovered();
                if (focus) {
                    // The navigation focus on the button with its cursor shown, as after arrowing to it.
                    ImGui::SetFocusID(id, ImGui::GetCurrentWindowRead());
                    context.NavCursorVisible = true;
                    focus = false;
                }
            });
        };
        const auto press_space = [&] {
            kit_test::key(ImGuiKey_Space, true);
            draw();
            const bool spacePressed = pressed;
            draw();
            const bool spaceHeld = held;
            kit_test::key(ImGuiKey_Space, false);
            draw();
            return std::array<bool, 2>{spacePressed, spaceHeld};
        };
        draw();

        // Enabled, both paths press it: the checks below test the paths, not a frame that never acts.
        ImGui::ActivateItemByID(id);
        draw();
        CHECK(pressed);
        draw();
        focus = true;
        draw();
        CHECK(press_space() == std::array<bool, 2>{true, true});

        // Disabled (the toolbar's Undo during play): ActivateItemByID, as tests and automation press widgets.
        disabled = true;
        ImGui::ActivateItemByID(id);
        draw();
        CHECK_FALSE(pressed);
        CHECK_FALSE(held);
        const record_item *recorded = kit.record().find("button");
        REQUIRE(recorded != nullptr);
        CHECK(recorded->has(item_state_flags::DISABLED));
        CHECK_FALSE(recorded->has(item_state_flags::PRESSED));
        // Space while it keeps the navigation focus (Stop once play ends): neither pressed nor held.
        CHECK(context.NavId == id);
        CHECK(press_space() == std::array<bool, 2>{false, false});
        CHECK(context.ActiveId == 0);

        // Under the mouse it claims ImGui's hovered id, as a disabled ImGui item does, and reports no hover.
        frame.set_mouse(math::vec2(60.0f, 60.0f), false);
        draw();
        draw();
        CHECK(hoveredId == id);
        CHECK_FALSE(hovered);
    }

    TEST_CASE("regression - widget-core-6 index scopes hash the index as data, so '###' bytes never collide") {
        kit_test::kit_test_frame frame;
        (void) frame.frame([] {
            // Little-endian 01 23 23 23 and 02 23 23 23: a label's hash restarts after "###" and drops the first byte.
            constexpr u64 FIRST = 0x23232301;
            constexpr u64 SECOND = 0x23232302;
            const ImGuiID seed = ImGui::GetCurrentWindowRead()->IDStack.back();
            u32 first = 0;
            u32 second = 0;
            {
                const id_scope scope(FIRST);
                first = widget_id("row");
            }
            {
                const id_scope scope(SECOND);
                second = widget_id("row");
            }
            CHECK(first != second);
            CHECK(first == ImHashStr("row", 0, ImHashData(&FIRST, sizeof(FIRST), seed)));
        });
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Keyboard shortcuts

    TEST_CASE("to_string - the shortcut routes") {
        CHECK(to_string(shortcut_route::FOCUSED) == "focused");
        CHECK(to_string(shortcut_route::GLOBAL) == "global");
        CHECK(to_string(static_cast<shortcut_route>(9)).empty());
    }

    TEST_CASE("shortcut - true in the frame its key goes down with exactly its modifiers") {
        using platform::key;
        using platform::key_modifier_flags;
        kit_test::kit_test_frame frame;
        ImGuiIO &io = ImGui::GetIO();
        bool ctrlS = false;
        bool ctrlShiftS = false;
        bool superS = false;
        bool f5 = false;
        bool shiftF5 = false;
        const key_modifier_flags ctrlShift = key_modifier_flags::CONTROL | key_modifier_flags::SHIFT;
        const auto draw = [&] {
            (void) frame.frame([&] {
                ctrlS = shortcut(key::S, key_modifier_flags::CONTROL, shortcut_route::GLOBAL);
                ctrlShiftS = shortcut(key::S, ctrlShift, shortcut_route::GLOBAL);
                superS = shortcut(key::S, key_modifier_flags::SUPER, shortcut_route::GLOBAL);
                f5 = shortcut(key::F5, key_modifier_flags::NONE, shortcut_route::GLOBAL);
                shiftF5 = shortcut(key::F5, key_modifier_flags::SHIFT, shortcut_route::GLOBAL);
            });
        };
        // The routes are claimed in the frames before a press.
        draw();
        draw();

        // Ctrl+S: once, in the frame S goes down; not while it is held.
        io.AddKeyEvent(ImGuiMod_Ctrl, true);
        draw();
        CHECK_FALSE(ctrlS);
        kit_test::key(ImGuiKey_S, true);
        draw();
        CHECK(ctrlS);
        CHECK_FALSE(ctrlShiftS);
        CHECK_FALSE(superS);
        draw();
        CHECK_FALSE(ctrlS);
        kit_test::key(ImGuiKey_S, false);
        // Ctrl+Shift+S is a chord of its own.
        io.AddKeyEvent(ImGuiMod_Shift, true);
        draw();
        kit_test::key(ImGuiKey_S, true);
        draw();
        CHECK(ctrlShiftS);
        CHECK_FALSE(ctrlS);
        kit_test::key(ImGuiKey_S, false);
        io.AddKeyEvent(ImGuiMod_Shift, false);
        io.AddKeyEvent(ImGuiMod_Ctrl, false);
        draw();
        // Super+S (the Windows or the Command key).
        io.AddKeyEvent(ImGuiMod_Super, true);
        draw();
        kit_test::key(ImGuiKey_S, true);
        draw();
        CHECK(superS);
        CHECK_FALSE(ctrlS);
        kit_test::key(ImGuiKey_S, false);
        io.AddKeyEvent(ImGuiMod_Super, false);
        draw();
        // S alone is none of them.
        kit_test::key(ImGuiKey_S, true);
        draw();
        CHECK_FALSE(ctrlS);
        CHECK_FALSE(ctrlShiftS);
        CHECK_FALSE(superS);
        kit_test::key(ImGuiKey_S, false);
        draw();
        // F5 and Shift+F5, as the play shortcuts.
        kit_test::key(ImGuiKey_F5, true);
        draw();
        CHECK(f5);
        CHECK_FALSE(shiftF5);
        kit_test::key(ImGuiKey_F5, false);
        io.AddKeyEvent(ImGuiMod_Shift, true);
        draw();
        kit_test::key(ImGuiKey_F5, true);
        draw();
        CHECK(shiftF5);
        CHECK_FALSE(f5);
        kit_test::key(ImGuiKey_F5, false);
        io.AddKeyEvent(ImGuiMod_Shift, false);
        draw();
    }

    TEST_CASE("shortcut - a key names the ImGui key the engine forwards it as, and the lock flags are no modifier") {
        using platform::key;
        using platform::key_modifier_flags;
        kit_test::kit_test_frame frame;
        ImGuiIO &io = ImGui::GetIO();
        // Keys from every range of the engine's numbering: letters, digits, function keys, the keypad, named keys.
        const std::array<std::pair<key, ImGuiKey>, 9> keys = {{
            {key::A, ImGuiKey_A},
            {key::NUM_7, ImGuiKey_7},
            {key::F12, ImGuiKey_F12},
            {key::F24, ImGuiKey_F24},
            {key::KP_3, ImGuiKey_Keypad3},
            {key::ENTER, ImGuiKey_Enter},
            {key::DEL, ImGuiKey_Delete},
            {key::ESCAPE, ImGuiKey_Escape},
            {key::LEFT, ImGuiKey_LeftArrow},
        }};
        std::array<bool, 9> answered = {};
        // CAPS_LOCK and NUM_LOCK in the flags change nothing: Alt and the key are the chord.
        const key_modifier_flags modifiers = key_modifier_flags::ALT | key_modifier_flags::CAPS_LOCK |
          key_modifier_flags::NUM_LOCK;
        const auto draw = [&] {
            (void) frame.frame([&] {
                for (usize index = 0; index < keys.size(); ++index) {
                    answered[index] = shortcut(keys[index].first, modifiers, shortcut_route::GLOBAL);
                }
            });
        };
        draw();
        draw();
        // Alt held, so keyboard navigation takes no key (Enter, Escape, the arrows).
        io.AddKeyEvent(ImGuiMod_Alt, true);
        draw();
        for (usize pressed = 0; pressed < keys.size(); ++pressed) {
            CAPTURE(platform::to_string(keys[pressed].first));
            kit_test::key(keys[pressed].second, true);
            draw();
            for (usize index = 0; index < answered.size(); ++index) {
                CHECK(answered[index] == (index == pressed));
            }
            kit_test::key(keys[pressed].second, false);
            draw();
        }
        io.AddKeyEvent(ImGuiMod_Alt, false);
        draw();
    }

    TEST_CASE("shortcut - FOCUSED answers while its window has the focus, GLOBAL whatever has it") {
        using platform::key;
        using platform::key_modifier_flags;
        kit_test::kit_test_frame frame;
        bool focusedPressed = false;
        bool globalPressed = false;
        const char *focus = nullptr;
        const auto draw = [&] {
            (void) frame.frame([&] {
                if (focus != nullptr) {
                    ImGui::SetWindowFocus(focus);
                }
                focusedPressed = shortcut(key::F2);
                globalPressed = shortcut(key::F3, key_modifier_flags::NONE, shortcut_route::GLOBAL);
                ImGui::SetNextWindowPos(ImVec2(400.0f, 300.0f));
                ImGui::SetNextWindowSize(ImVec2(100.0f, 100.0f));
                ImGui::Begin("Other", nullptr, ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing);
                ImGui::End();
            });
        };
        const auto tap = [&](ImGuiKey pressed) {
            kit_test::key(pressed, true);
            draw();
            const std::array<bool, 2> result = {focusedPressed, globalPressed};
            kit_test::key(pressed, false);
            draw();
            return result;
        };
        // The window the shortcuts are submitted in has the focus.
        focus = "Kit";
        draw();
        draw();
        CHECK(tap(ImGuiKey_F2) == std::array<bool, 2>{true, false});
        CHECK(tap(ImGuiKey_F3) == std::array<bool, 2>{false, true});
        // Another window has it: the focused route waits, the global one answers.
        focus = "Other";
        draw();
        draw();
        REQUIRE(ImGui::GetCurrentContext()->NavWindow != nullptr);
        CHECK(std::string_view(ImGui::GetCurrentContext()->NavWindow->Name) == "Other");
        CHECK(tap(ImGuiKey_F2) == std::array<bool, 2>{false, false});
        CHECK(tap(ImGuiKey_F3) == std::array<bool, 2>{false, true});
    }

    TEST_CASE("shortcut - false for a key ImGui has none for and outside an ImGui frame") {
        using platform::key;
        using platform::key_modifier_flags;
        kit_test::kit_test_frame frame;
        bool unknown = true;
        bool beyond = true;
        (void) frame.frame([&] {
            unknown = shortcut(key::UNKNOWN, key_modifier_flags::NONE, shortcut_route::GLOBAL);
            beyond = shortcut(key::F25, key_modifier_flags::NONE, shortcut_route::GLOBAL);
        });
        CHECK_FALSE(unknown);
        CHECK_FALSE(beyond);
        ImGuiContext *context = ImGui::GetCurrentContext();
        ImGui::SetCurrentContext(nullptr);
        CHECK_FALSE(shortcut(key::S, key_modifier_flags::CONTROL, shortcut_route::GLOBAL));
        ImGui::SetCurrentContext(context);
    }
}

// Phase 3's authoring additions (docs/design/04b_editor_widget_kit.md 3.16.4): the mouse buttons a widget answers to
// (a picture's input surface) and the size left in the content region.

TEST_SUITE("editor/kit/widget") {
    TEST_CASE("widget_options - the buttons a widget answers to: RIGHT only the right one, ALL each of the three") {
        kit_test::kit_test_frame frame;
        const rect leftOnly = rect::at(math::vec2(10.0f, 10.0f), math::vec2(100.0f, 40.0f));
        const rect rightOnly = rect::at(math::vec2(10.0f, 60.0f), math::vec2(100.0f, 40.0f));
        const rect all = rect::at(math::vec2(10.0f, 110.0f), math::vec2(100.0f, 40.0f));
        std::array<u32, 3> pressed = {};
        std::array<bool, 3> held = {};
        const auto draw = [&] {
            (void) frame.frame([&] {
                const std::array<std::pair<const char *, rect>, 3> widgets = {
                    std::pair<const char *, rect>{"left", leftOnly},
                    std::pair<const char *, rect>{"right", rightOnly},
                    std::pair<const char *, rect>{"all", all},
                };
                for (usize index = 0; index < widgets.size(); ++index) {
                    widget_options options = {};
                    if (index == 1) {
                        options.buttons = mouse_button_flags::RIGHT;
                    } else if (index == 2) {
                        options.buttons = mouse_button_flags::ALL;
                    } else {
                        options.buttons = mouse_button_flags::NONE;
                    }
                    widget_scope scope(widgets[index].first, widgets[index].second, options);
                    pressed[index] += scope.pressed() ? 1u : 0u;
                    held[index] = scope.held();
                }
            });
        };
        const auto click = [&](const rect &area, ImGuiMouseButton button) {
            frame.set_mouse(area.centre(), false);
            draw();
            draw();
            ImGui::GetIO().AddMouseButtonEvent(button, true);
            draw();
            const std::array<bool, 3> during = held;
            ImGui::GetIO().AddMouseButtonEvent(button, false);
            draw();
            return during;
        };
        // NONE is ImGui's default, the left button; the right button does nothing to it.
        CHECK(click(leftOnly, ImGuiMouseButton_Left)[0]);
        CHECK(pressed[0] == 1);
        CHECK_FALSE(click(leftOnly, ImGuiMouseButton_Right)[0]);
        CHECK(pressed[0] == 1);
        // RIGHT: the right button holds and presses it, the left one never.
        CHECK_FALSE(click(rightOnly, ImGuiMouseButton_Left)[1]);
        CHECK(pressed[1] == 0);
        CHECK(click(rightOnly, ImGuiMouseButton_Right)[1]);
        CHECK(pressed[1] == 1);
        // ALL: each of the three.
        CHECK(click(all, ImGuiMouseButton_Left)[2]);
        CHECK(click(all, ImGuiMouseButton_Right)[2]);
        CHECK(click(all, ImGuiMouseButton_Middle)[2]);
        CHECK(pressed[2] == 3);
    }

    TEST_CASE("available_size - the width and height left in the window's content region below the cursor") {
        kit_test::kit_test_frame frame(math::vec2(640.0f, 480.0f));
        math::vec2 before(0.0f);
        math::vec2 after(0.0f);
        (void) frame.frame([&] {
            before = available_size();
            widget_scope scope("", math::vec2(100.0f, 30.0f), widget_options{.interactive = false});
            after = available_size();
        });
        CHECK(before == math::vec2(640.0f, 480.0f));
        // Below the item just placed: the full width again, the height less the item.
        CHECK(after == math::vec2(640.0f, 450.0f));
    }

    TEST_CASE("set_clipboard_text - hands the text to ImGui's clipboard hook, whole, and nothing outside a frame") {
        kit_test::kit_test_frame frame;
        static std::string copied = {};
        static int calls = 0;
        copied.clear();
        calls = 0;
        ImGui::GetPlatformIO().Platform_SetClipboardTextFn = [](ImGuiContext *, const char *text) {
            copied = text != nullptr ? text : "";
            ++calls;
        };
        // A view into a larger text: only its own characters go, terminated.
        const std::string_view text = std::string_view("{\"position\":[1,2,3]} and more").substr(0, 20);
        (void) frame.frame([&] { set_clipboard_text(text); });
        CHECK(copied == "{\"position\":[1,2,3]}");
        CHECK(calls == 1);
        (void) frame.frame([&] { set_clipboard_text({}); });
        CHECK(copied.empty());
        CHECK(calls == 2);
    }

    TEST_CASE("stored_f32 and stored_bool - a window keeps a value under a key of the current id scope across frames") {
        kit_test::kit_test_frame frame;
        f32 first = -1.0f;
        f32 second = -1.0f;
        bool flag = false;
        // Nothing stored: the fallbacks.
        (void) frame.frame([&] {
            first = stored_f32("angle", 7.5f);
            flag = stored_bool("valid", true);
        });
        CHECK(first == 7.5f);
        CHECK(flag);
        (void) frame.frame([&] {
            store_f32("angle", 100.0f);
            store_bool("valid", false);
            {
                // The same key in another scope is another value.
                const id_scope other("other");
                store_f32("angle", -3.0f);
            }
        });
        (void) frame.frame([&] {
            first = stored_f32("angle");
            flag = stored_bool("valid", true);
            const id_scope other("other");
            second = stored_f32("angle");
        });
        CHECK(first == 100.0f);
        CHECK_FALSE(flag);
        CHECK(second == -3.0f);
        // An empty key stores nothing and reads the fallback.
        (void) frame.frame([&] {
            store_f32({}, 9.0f);
            first = stored_f32({}, 1.0f);
            store_bool({}, true);
            flag = stored_bool({}, false);
        });
        CHECK(first == 1.0f);
        CHECK_FALSE(flag);
    }
}
