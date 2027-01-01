#include "conjure/testing/doctest.h"

#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/assert_capture.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/soft_raster.h"

#include "kit/support/kit_test_support.h"
#include "kit/text/bundled_font_support.h"

#include "editor/kit/colour_forms.h"
#include "editor/kit/edit_session.h"
#include "editor/kit/number_math.h"
#include "editor/kit/typography.h"

#include "conjure/core/image.h"
#include "conjure/core/log.h"
#include "conjure/core/math.h"
#include "conjure/core/types.h"
#include "conjure/editor/kit/containers.h"
#include "conjure/editor/kit/controls.h"
#include "conjure/editor/kit/fields.h"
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
#include <cfloat>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <functional>
#include <initializer_list>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

// fields.h (docs/design/04b_editor_widget_kit.md 3.16.4, phase 0 memo section 1): the edit_result sequences of the
// shared edit session (Enter, Escape, a click elsewhere, the displaced owner, keyboard activation), number fields that
// drag live and edit their text through from_chars with the C15 spellings, vector fields with joined axis tags, the
// colour swatch's placeholder, the asset slot, the field marks, and no stock ImGui.

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::kit;

namespace {
    /// <summary>
    /// The edit_results of a field summed over frames.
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

        [[nodiscard]] bool operator==(const edit_log &) const = default;
    };

    /// <summary>
    /// An edit_log that counts the refused texts too.
    /// </summary>
    struct typed_log : edit_log {
        u32 refused = 0;

        void add(const edit_result &result) noexcept {
            edit_log::add(result);
            refused += result.refused ? 1 : 0;
        }
    };

    /// <summary>
    /// Where the field of a sum's test lies.
    /// </summary>
    const rect SUM_BOUNDS = rect::at(math::vec2(20.0f, 100.0f), math::vec2(100.0f, 22.0f));

    /// <summary>
    /// A row that edits several objects, which notes each text it is asked about ("1: 5" for a 5 in the second
    /// component) and takes them or not.
    /// </summary>
    class noted_texts final : public typed_text_reader {
        public:
            std::vector<std::string> asked = {};
            bool takes = true;

            [[nodiscard]] bool read(const typed_text &typed) override {
                asked.push_back(std::format("{}: {}{}", typed.part, typed.text, typed.picker ? " in a picker" : ""));
                return takes;
            }
    };

    /// <summary>
    /// The text ImGui's clipboard hooks hold in this test's context (capture_clipboard installs them).
    /// </summary>
    std::string sClipboard = {};

    void capture_clipboard() {
        sClipboard.clear();
        ImGuiPlatformIO &platform = ImGui::GetPlatformIO();
        platform.Platform_SetClipboardTextFn = [](ImGuiContext *, const char *text) {
            sClipboard = text != nullptr ? text : "";
        };
        platform.Platform_GetClipboardTextFn = [](ImGuiContext *) {
            return sClipboard.c_str();
        };
    }

    [[nodiscard]] theme_colour colour_of(kit_test::kit_test_frame &frame, colour_token token) {
        return frame.kit().tokens().colour(token);
    }

    [[nodiscard]] const record_item &recorded(kit_test::kit_test_frame &frame, std::string_view key) {
        const record_item *item = frame.kit().record().find(key);
        REQUIRE(item != nullptr);
        return *item;
    }

    /// <summary>
    /// Asks for a keyboard edit of an item on the next frame, as Enter does on the focused item: ImGui's
    /// ActivateItemByID with the PreferInput flag Enter carries.
    /// </summary>
    void enter_on(u32 id) {
        ImGui::ActivateItemByID(id);
        ImGui::GetCurrentContext()->NavNextActivateFlags = ImGuiActivateFlags_PreferInput;
    }

    /// <summary>
    /// Presses and releases a key over two frames of 'draw'.
    /// </summary>
    void tap(ImGuiKey which, const std::function<void()> &draw) {
        kit_test::key(which, true);
        draw();
        kit_test::key(which, false);
        draw();
    }

    /// <summary>
    /// Lets ImGui's double-click time pass (20 frames at 1/60 s), so the next click is a single one.
    /// </summary>
    void wait(const std::function<void()> &draw) {
        for (i32 frame = 0; frame < 20; ++frame) {
            draw();
        }
    }

    /// <summary>
    /// The item ImGui holds active (0: none).
    /// </summary>
    [[nodiscard]] u32 active_id() {
        return ImGui::GetCurrentContext()->ActiveId;
    }

    /// <summary>
    /// Hovers 'point' for two frames of 'draw' (the first lets ImGui know the window, so the hover counts), then
    /// presses the left button there for one frame; the button stays down.
    /// </summary>
    void press(kit_test::kit_test_frame &frame, const math::vec2 &point, const std::function<void()> &draw) {
        frame.set_mouse(point, false);
        draw();
        draw();
        frame.set_mouse(point, true);
        draw();
    }

    /// <summary>
    /// Releases the left button at 'point' for one frame of 'draw'.
    /// </summary>
    void release(kit_test::kit_test_frame &frame, const math::vec2 &point, const std::function<void()> &draw) {
        frame.set_mouse(point, false);
        draw();
    }

    /// <summary>
    /// Asks for a keyboard edit of a field ('enter_on'), types 'text' over its selected text and presses Enter.
    /// </summary>
    void enter_text(u32 id, const char *text, const std::function<void()> &draw) {
        enter_on(id);
        draw();
        draw();
        kit_test::type_text(text);
        draw();
        tap(ImGuiKey_Enter, draw);
    }

    /// <summary>
    /// Drags a number field over 'value' (speed 1) by 'distance' pixels, presses Escape and releases; returns the
    /// value then, which Escape should have put back.
    /// </summary>
    template <typename ValueType>
    [[nodiscard]] ValueType drag_then_escape(ValueType start, f32 distance) {
        kit_test::kit_test_frame frame;
        ValueType value = start;
        edit_log log = {};
        u64 dragNumber = 0;
        const rect bounds = rect::at(math::vec2(20.0f, 100.0f), math::vec2(200.0f, 22.0f));
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                log.add(number_field("value", value, {.speed = 1.0}, bounds));
                dragNumber = drag_of_frame();
            });
        };
        press(frame, math::vec2(120.0f, 111.0f), draw);
        frame.set_mouse(math::vec2(120.0f + distance, 111.0f), true);
        draw();
        CHECK(log.started == 1);
        CHECK(value != start);
        CHECK(dragNumber != 0);
        const u64 dragged = dragNumber;
        kit_test::key(ImGuiKey_Escape, true);
        draw();
        CHECK(dragNumber == dragged);       // the start value goes back as part of the same edit
        kit_test::key(ImGuiKey_Escape, false);
        release(frame, math::vec2(120.0f + distance, 111.0f), draw);
        CHECK(log.cancelled == 1);
        CHECK(log.committed == 0);
        return value;
    }

    /// <summary>
    /// ImGui's allocator, except that the block of one chosen context is kept when ImGui frees it and handed to the
    /// next context ImGui makes: that context lands at the destroyed one's address, as any allocator may place it.
    /// Restores ImGui's allocator when it ends.
    /// </summary>
    class context_recycler {
        private:
            ImGuiMemAllocFunc mAllocate = nullptr;
            ImGuiMemFreeFunc mFree = nullptr;
            void *mUserData = nullptr;
            const void *mChosen = nullptr;          // the context whose block is kept when it is freed
            void *mKept = nullptr;                  // the kept block, until a context takes it

        public:
            context_recycler() {
                ImGui::GetAllocatorFunctions(&mAllocate, &mFree, &mUserData);
                ImGui::SetAllocatorFunctions(&allocate, &release, this);
            }

            ~context_recycler() {
                ImGui::SetAllocatorFunctions(mAllocate, mFree, mUserData);
                if (mKept != nullptr) {
                    mFree(mKept, mUserData);
                }
            }

            context_recycler(const context_recycler &) = delete;
            context_recycler &operator=(const context_recycler &) = delete;
            context_recycler(context_recycler &&) = delete;
            context_recycler &operator=(context_recycler &&) = delete;

        public:
            /// <summary>
            /// Keeps the block of 'context' when ImGui frees it.
            /// </summary>
            void keep(const ImGuiContext *context) noexcept {
                mChosen = context;
            }

        private:
            static void *allocate(usize size, void *userData) {
                context_recycler &self = *static_cast<context_recycler *>(userData);
                if (size == sizeof(ImGuiContext) && self.mKept != nullptr) {
                    return std::exchange(self.mKept, nullptr);
                }
                return self.mAllocate(size, self.mUserData);
            }

            static void release(void *block, void *userData) {
                context_recycler &self = *static_cast<context_recycler *>(userData);
                if (block != nullptr && block == self.mChosen) {
                    self.mKept = block;
                    self.mChosen = nullptr;
                    return;
                }
                self.mFree(block, self.mUserData);
            }
    };

    /// <summary>
    /// True when a pixel shows a colour, within two levels per channel (the rasteriser's fixed-point sampling may put
    /// a fully covered texel one level off).
    /// </summary>
    [[nodiscard]] bool shows(const core::rgba8 &pixel, const theme_colour &colour) noexcept {
        constexpr int SLACK = 2;
        return std::abs(pixel.r - colour.r) <= SLACK && std::abs(pixel.g - colour.g) <= SLACK &&
          std::abs(pixel.b - colour.b) <= SLACK && std::abs(pixel.a - colour.a) <= SLACK;
    }

    /// <summary>
    /// A number field with a track from 0 to 1 in a kit frame, as large as the owner's drawing of it: 190 x 22 px at
    /// (20, 100), its value from 26 on and its track from 80 to 200. Texts measure 7.2 px a character.
    /// </summary>
    template <typename ValueType>
    class track_probe {
        private:
            fixed_text_metrics mMetrics = fixed_text_metrics();     // outlives the frame that measures with it

        public:
            kit_test::kit_test_frame frame;
            number_field_props props = {.minimum = 0.0, .maximum = 1.0, .track = true};
            rect bounds = rect::at(math::vec2(20.0f, 100.0f), math::vec2(190.0f, 22.0f));
            item_state_flags look = item_state_flags::NONE;         // as the Widget Gallery's columns preview it
            edit_log log = {};
            std::function<void()> draw = {};
            const ImGuiWindow *window = nullptr;
            ValueType value = {};
            u32 id = 0;
            bool disabled = false;

        public:
            explicit track_probe(ValueType start) :
                value(start) {
                frame.kit().set_metrics(&mMetrics);
                draw = [this] {
                    window = frame.frame([this] {
                        const state_preview_scope preview(look);
                        const disabled_scope off(disabled);
                        id = field_id("share");
                        log.add(number_field("share", value, props, bounds));
                    });
                };
                draw();
            }

            ~track_probe() = default;

            track_probe(const track_probe &) = delete;
            track_probe &operator=(const track_probe &) = delete;
            track_probe(track_probe &&) = delete;
            track_probe &operator=(track_probe &&) = delete;

        public:
            /// <summary>
            /// The left button at 'x' in the field's middle for one frame.
            /// </summary>
            void point(f32 x, bool down) {
                frame.set_mouse(math::vec2(x, 111.0f), down);
                draw();
            }

            /// <summary>
            /// Hovers 'x', then presses there. A press right after another one's release is its double click.
            /// </summary>
            void press_at(f32 x) {
                press(frame, math::vec2(x, 111.0f), draw);
            }

            [[nodiscard]] std::string_view text() {
                return frame.kit().record().text_of(recorded(frame, "##share"));
            }

            [[nodiscard]] usize count(const theme_colour &colour) const {
                return kit_test::count_vertices(kit_test::window_draw_list(window), colour);
            }

            [[nodiscard]] rect painted(const theme_colour &colour) const {
                return kit_test::vertex_bounds(kit_test::window_draw_list(window), colour);
            }

            /// <summary>
            /// The empty part of the line, a colour nothing else in the field takes: whether the track is drawn.
            /// </summary>
            [[nodiscard]] theme_colour line() {
                constexpr f32 TOWARDS_FAINT = 0.3f;
                const theme_colour edge = colour_of(frame, colour_token::CONTROL_LINE);
                return mix_theme_colours(edge, colour_of(frame, colour_token::FAINT), TOWARDS_FAINT);
            }
    };

    /// <summary>
    /// The value of a field with a track after the pointer pressed the first of 'places' and went to the others, the
    /// button then up. The last value is the one committed, in one edit.
    /// </summary>
    template <typename ValueType>
    [[nodiscard]] ValueType slide(
      ValueType start,
      f64 minimum,
      f64 maximum,
      f32 width,
      std::initializer_list<f32> places
    ) {
        track_probe<ValueType> probe(start);
        probe.props.minimum = minimum;
        probe.props.maximum = maximum;
        probe.bounds.max.x = probe.bounds.min.x + width;
        probe.press_at(*places.begin());
        for (const f32 x : places) {
            probe.point(x, true);
        }
        const ValueType last = probe.value;
        probe.point(*(places.end() - 1), false);
        CHECK(probe.log.started == 1);
        CHECK(probe.log.committed == 1);
        CHECK(probe.value == last);
        return probe.value;
    }

    /// <summary>
    /// One kit frame of 'kit' in the context of 'scope', as kit_test_frame::frame runs it: for a kit context that
    /// outlives the ImGui contexts it draws in.
    /// </summary>
    void kit_frame(editor::ui::imgui_frame_scope &scope, kit_context &kit, const std::function<void()> &body) {
        scope.begin_frame();
        kit.begin_frame();
        const math::vec2 size = scope.display_size();
        ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
        ImGui::SetNextWindowSize(ImVec2(size.x, size.y));
        constexpr ImGuiWindowFlags FLAGS = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings |
          ImGuiWindowFlags_NoMove;
        (void) ImGui::Begin("Kit", nullptr, FLAGS);
        body();
        ImGui::End();
        (void) kit.end_frame();
        scope.end_frame();
    }
}

TEST_SUITE("editor/kit/fields") {
    TEST_CASE("height_of and measure - fields are 22 and 26 tall and fill their line unless given a width") {
        const fixed_text_metrics metrics;
        const token_set tokens = make_token_set(kit_test::builtin("Midnight"));
        CHECK(height_of(field_height::SMALL, tokens) == 22.0f);
        CHECK(height_of(field_height::REGULAR, tokens) == 26.0f);
        CHECK(height_of(field_height::REGULAR, make_token_set(kit_test::builtin("Midnight"), 2.0f)) == 52.0f);
        CHECK(measure(text_field_props{}, metrics, tokens) == math::vec2(0.0f, 22.0f));
        CHECK(measure(text_field_props{.width = 60.0f}, metrics, tokens) == math::vec2(60.0f, 22.0f));
        CHECK(measure(search_field_props{}, metrics, tokens) == math::vec2(0.0f, 26.0f));
        CHECK(measure(number_field_props{.width = 60.0f}, metrics, tokens) == math::vec2(60.0f, 22.0f));
        CHECK(measure(vector_field_props{}, metrics, tokens) == math::vec2(0.0f, 22.0f));
        CHECK(measure(colour_swatch_props{}, metrics, tokens) == math::vec2(0.0f, 22.0f));
        CHECK(measure(asset_slot_props{.width = 198.0f}, metrics, tokens) == math::vec2(198.0f, 22.0f));

        kit_test::kit_test_frame frame;
        std::string value = "World";
        (void) frame.frame([&] {
            (void) text_field("space", value);
        });
        const record_item &item = recorded(frame, "##space");
        CHECK(item.kind == widget_kind::TEXT_FIELD);
        CHECK(item.bounds.size() == math::vec2(800.0f, 22.0f));
    }

    TEST_CASE("text_field - a click starts an edit, typing changes it, Enter commits once") {
        kit_test::kit_test_frame frame;
        std::string value = "Cell (19)";
        edit_log log = {};
        u32 id = 0;
        const rect bounds = rect::at(math::vec2(20.0f, 20.0f), math::vec2(200.0f, 26.0f));
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                id = field_id("name");
                log.add(text_field("name", value, {.role = type_role::TITLE, .height = field_height::REGULAR}, bounds));
            });
        };
        frame.set_mouse(math::vec2(500.0f, 500.0f), false);
        draw();
        CHECK(log == edit_log{});
        CHECK(recorded(frame, "##name").id == id);
        // A click to the right of the text puts the caret at its end.
        frame.set_mouse(math::vec2(210.0f, 30.0f), false);
        draw();
        draw();
        CHECK(ImGui::GetMouseCursor() == ImGuiMouseCursor_TextInput);
        CHECK(log == edit_log{});
        CHECK(frame.kit().edits().owner() == 0);
        frame.set_mouse(math::vec2(210.0f, 30.0f), true);
        draw();
        CHECK(log.started == 1);
        CHECK(frame.kit().edits().owns(id));
        CHECK(recorded(frame, "##name").line == colour_token::ACCENT);
        frame.set_mouse(math::vec2(210.0f, 30.0f), false);
        draw();
        kit_test::type_text("!");
        draw();
        CHECK(log.changed >= 1);
        CHECK(value == "Cell (19)");
        tap(ImGuiKey_Enter, draw);
        CHECK(log == edit_log{1, log.changed, 1, 0});
        CHECK(value == "Cell (19)!");
        CHECK(frame.kit().edits().owner() == 0);
        // Still under the pointer: the hovered edge.
        CHECK(recorded(frame, "##name").line == colour_token::FAINT);
    }

    TEST_CASE("text_field - Escape cancels and leaves the value untouched, a click elsewhere commits") {
        kit_test::kit_test_frame frame;
        std::string value = "World";
        edit_log log = {};
        const rect bounds = rect::at(math::vec2(20.0f, 20.0f), math::vec2(200.0f, 22.0f));
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                log.add(text_field("space", value, {}, bounds));
            });
        };
        frame.set_mouse(math::vec2(210.0f, 30.0f), false);
        draw();
        draw();
        frame.set_mouse(math::vec2(210.0f, 30.0f), true);
        draw();
        frame.set_mouse(math::vec2(210.0f, 30.0f), false);
        draw();
        kit_test::type_text("zz");
        draw();
        tap(ImGuiKey_Escape, draw);
        CHECK(log == edit_log{1, log.changed, 0, 1});
        CHECK(value == "World");

        wait(draw);
        log = {};
        frame.set_mouse(math::vec2(210.0f, 30.0f), true);
        draw();
        frame.set_mouse(math::vec2(210.0f, 30.0f), false);
        draw();
        kit_test::type_text("s");
        draw();
        frame.set_mouse(math::vec2(500.0f, 500.0f), false);
        draw();
        frame.set_mouse(math::vec2(500.0f, 500.0f), true);
        draw();
        CHECK(log.committed == 1);
        CHECK(log.cancelled == 0);
        CHECK(value == "Worlds");
    }

    TEST_CASE("text_field - the displaced owner: a field drawn earlier takes the edit, the later one commits") {
        kit_test::kit_test_frame frame;
        std::string first = "one";
        std::string second = "two";
        edit_log firstLog = {};
        edit_log secondLog = {};
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                const rect firstBounds = rect::at(math::vec2(20.0f, 20.0f), math::vec2(180.0f, 22.0f));
                const rect secondBounds = rect::at(math::vec2(20.0f, 60.0f), math::vec2(180.0f, 22.0f));
                firstLog.add(text_field("first", first, {}, firstBounds));
                secondLog.add(text_field("second", second, {}, secondBounds));
            });
        };
        frame.set_mouse(math::vec2(190.0f, 70.0f), false);
        draw();
        draw();
        frame.set_mouse(math::vec2(190.0f, 70.0f), true);
        draw();
        frame.set_mouse(math::vec2(190.0f, 70.0f), false);
        draw();
        kit_test::type_text("!");
        draw();
        CHECK(secondLog.started == 1);
        CHECK(secondLog.changed >= 1);
        // The first field, drawn before the second, takes the session; the second's text waits in the pending slot
        // and is collected the same frame.
        frame.set_mouse(math::vec2(190.0f, 30.0f), false);
        draw();
        frame.set_mouse(math::vec2(190.0f, 30.0f), true);
        draw();
        CHECK(firstLog.started == 1);
        CHECK(secondLog.committed == 1);
        CHECK(second == "two!");
        CHECK(first == "one");
        CHECK(frame.kit().edits().pending_owner() == 0);
        frame.set_mouse(math::vec2(190.0f, 30.0f), false);
        draw();
        tap(ImGuiKey_Escape, draw);
        CHECK(firstLog.cancelled == 1);
        CHECK(first == "one");
    }

    TEST_CASE("fields - submitted in the frame Enter ends an edit, committed or not, not for Escape or a click away") {
        kit_test::kit_test_frame frame;
        std::string text = "World";
        f64 number = 1.5;
        std::array<f32, 3> vector = {1.0f, 2.0f, 3.0f};
        u32 textSubmitted = 0;
        u32 numberSubmitted = 0;
        u32 vectorSubmitted = 0;
        u32 numberId = 0;
        u32 vectorX = 0;
        const rect textBounds = rect::at(math::vec2(20.0f, 20.0f), math::vec2(200.0f, 22.0f));
        const rect numberBounds = rect::at(math::vec2(20.0f, 60.0f), math::vec2(100.0f, 22.0f));
        const rect vectorBounds = rect::at(math::vec2(20.0f, 100.0f), math::vec2(198.0f, 22.0f));
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                textSubmitted += text_field("text", text, {}, textBounds).submitted ? 1u : 0u;
                numberId = field_id("number");
                numberSubmitted += number_field("number", number, {}, numberBounds).submitted ? 1u : 0u;
                {
                    const id_scope ids("vector");
                    vectorX = field_id("x");
                }
                vectorSubmitted += vector_field("vector", vector, {}, vectorBounds).submitted ? 1u : 0u;
            });
        };
        const math::vec2 inText(210.0f, 30.0f);
        const auto click_text = [&] {
            wait(draw);
            frame.set_mouse(inText, true);
            draw();
            frame.set_mouse(inText, false);
            draw();
        };
        frame.set_mouse(inText, false);
        draw();
        draw();
        // Enter that commits a changed text.
        click_text();
        kit_test::type_text("!");
        draw();
        tap(ImGuiKey_Enter, draw);
        CHECK(textSubmitted == 1);
        CHECK(text == "World!");
        // Enter on a text left as it was: a submission without a commit.
        click_text();
        tap(ImGuiKey_Enter, draw);
        CHECK(textSubmitted == 2);
        // The keypad's Enter too.
        click_text();
        tap(ImGuiKey_KeypadEnter, draw);
        CHECK(textSubmitted == 3);
        // Escape and a click elsewhere end an edit without a submission.
        click_text();
        kit_test::type_text("x");
        draw();
        tap(ImGuiKey_Escape, draw);
        click_text();
        kit_test::type_text("y");
        draw();
        frame.set_mouse(math::vec2(500.0f, 500.0f), true);
        draw();
        frame.set_mouse(math::vec2(500.0f, 500.0f), false);
        draw();
        CHECK(textSubmitted == 3);
        CHECK(text == "World!y");
        // A number field's text edit and a vector component's report it alike.
        enter_text(numberId, "2.25", draw);
        CHECK(numberSubmitted == 1);
        CHECK(number == 2.25);
        enter_text(vectorX, "4", draw);
        CHECK(vectorSubmitted == 1);
        CHECK(vector[0] == 4.0f);
        CHECK(numberSubmitted == 1);
    }

    TEST_CASE("text_field - takeFocus starts its edit with the text selected, never twice, never while disabled") {
        kit_test::kit_test_frame frame;
        std::string value = "cell_open";
        u32 id = 0;
        u32 started = 0;
        bool focus = false;
        bool disabled = false;
        const rect bounds = rect::at(math::vec2(20.0f, 20.0f), math::vec2(200.0f, 22.0f));
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                id = field_id("asset");
                const disabled_scope off(disabled);
                started += text_field("asset", value, {.takeFocus = focus}, bounds).started ? 1u : 0u;
            });
        };
        draw();
        draw();
        REQUIRE(active_id() == 0);
        // Asked for, the edit starts in that frame with the keyboard and the whole text selected.
        focus = true;
        draw();
        CHECK(started == 1);
        CHECK(active_id() == id);
        const ImGuiInputTextState *state = ImGui::GetInputTextState(id);
        REQUIRE(state != nullptr);
        CHECK(state->HasSelection());
        // Asked for again while it edits: the edit goes on, nothing starts again.
        draw();
        draw();
        CHECK(started == 1);
        CHECK(active_id() == id);
        focus = false;
        // Typing replaces the selected text.
        kit_test::type_text("cell_closed");
        draw();
        tap(ImGuiKey_Enter, draw);
        CHECK(value == "cell_closed");
        CHECK(active_id() == 0);
        // Disabled, the request starts nothing.
        disabled = true;
        focus = true;
        draw();
        draw();
        CHECK(started == 1);
        CHECK(active_id() == 0);
    }

    TEST_CASE("text_field - an idle caret keeps its blink after thirty hours and beyond") {
        kit_test::kit_test_frame frame;
        std::string value = "Filter";
        const rect bounds = rect::at(math::vec2(20.0f), math::vec2(200.0f, 22.0f));
        u32 id = 0;
        constexpr f32 TICK = 1.0f / 144.0f;
        const auto draw = [&] {
            (void) frame.frame([&] {
                id = field_id("filter");
                ImGuiIO &io = ImGui::GetIO();
                const f32 previous = io.DeltaTime;
                io.DeltaTime = TICK;
                (void) text_field("filter", value, {.takeFocus = true}, bounds);
                io.DeltaTime = previous;
            });
        };
        draw();
        draw();
        REQUIRE(active_id() == id);
        ImGuiInputTextState &state = CONJURE_REQUIRE_NOT_NULL(ImGui::GetInputTextState(id));
        for (const f32 idle : {108000.0f, 131073.0f}) {
            state.CursorAnim = idle;
            const f32 phase = std::fmod(idle, 1.20f);
            draw();
            REQUIRE(active_id() == id);
            CHECK(std::abs(state.CursorAnim - (phase + TICK)) < 1.0e-6f);
        }
        state.CursorAnim = -0.30f;
        draw();
        CHECK(std::abs(state.CursorAnim - (-0.30f + TICK)) < 1.0e-6f);
    }

    TEST_CASE("text_field - keyboard activation starts an edit with the text selected") {
        kit_test::kit_test_frame frame;
        std::string value = "cell_open";
        edit_log log = {};
        u32 id = 0;
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                id = field_id("asset");
                log.add(text_field("asset", value));
            });
        };
        draw();
        ImGui::ActivateItemByID(id);
        draw();
        draw();
        CHECK(log.started == 1);
        kit_test::type_text("cell_closed");
        draw();
        tap(ImGuiKey_Enter, draw);
        CHECK(log.committed == 1);
        CHECK(value == "cell_closed");
    }

    TEST_CASE("text_field - its look at rest, hovered, editing, focused and disabled, and with each mark") {
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        std::string value = "World";
        std::string empty = {};
        const rect bounds = rect::at(math::vec2(40.0f, 40.0f), math::vec2(198.0f, 22.0f));
        const auto look_of = [&](item_state_flags look, const text_field_props &props) {
            (void) frame.frame([&] {
                const state_preview_scope preview(look);
                (void) text_field("field", value, props, bounds);
            });
            return recorded(frame, "##field");
        };
        const record_item rest = look_of(item_state_flags::NONE, {});
        CHECK(tone_colours{rest.fill, rest.line, rest.text} == tone_colours{colour_token::SUNKEN,
          colour_token::CONTROL_LINE, colour_token::STRONG});
        CHECK(rest.role == type_role::BODY);
        CHECK(frame.kit().record().text_of(rest) == "World");
        CHECK(look_of(item_state_flags::HOVERED, {}).line == colour_token::FAINT);
        CHECK(look_of(item_state_flags::HELD, {}).line == colour_token::ACCENT);
        CHECK(look_of(item_state_flags::NONE, {.role = type_role::MONO}).role == type_role::MONO);
        CHECK(look_of(item_state_flags::NONE, {.marks = field_mark_flags::INVALID}).line == colour_token::ERR);
        const record_item readOnly = look_of(item_state_flags::NONE, {.marks = field_mark_flags::READ_ONLY});
        CHECK(readOnly.fill == colour_token::CLEAR);
        CHECK(readOnly.text == colour_token::MUTED);
        CHECK(look_of(item_state_flags::HOVERED, {.marks = field_mark_flags::PERSISTED}).line == colour_token::PERSIST);
        const field_mark_flags persistedInvalid = field_mark_flags::PERSISTED | field_mark_flags::INVALID;
        CHECK(look_of(item_state_flags::NONE, {.marks = persistedInvalid}).line == colour_token::ERR);

        // The persisted mark: a persistSoft ring just outside; the focus ring, accent, likewise.
        const ImGuiWindow *persisted = frame.frame([&] {
            (void) text_field("field", value, {.marks = field_mark_flags::PERSISTED}, bounds);
        });
        const rect ring = kit_test::vertex_bounds(kit_test::window_draw_list(persisted),
          colour_of(frame, colour_token::PERSIST_SOFT));
        CHECK(ring.min.x < bounds.min.x);
        CHECK(kit_test::near(ring, bounds.inset(-2.0f), 0.01f));
        const ImGuiWindow *focused = frame.frame([&] {
            const state_preview_scope preview(item_state_flags::FOCUSED);
            (void) text_field("field", value, {}, bounds);
        });
        const rect focusRing = kit_test::vertex_bounds(kit_test::window_draw_list(focused),
          colour_of(frame, colour_token::FOCUS_RING));
        CHECK(focusRing.max.x > bounds.max.x);
        CHECK(kit_test::near(focusRing, bounds.inset(-2.0f), 0.01f));

        // The placeholder shows, in faint, only while the field is empty.
        (void) frame.frame([&] {
            (void) text_field("empty", empty, {.placeholder = "Search entities"});
            (void) text_field("full", value, {.placeholder = "Search entities"});
        });
        CHECK(frame.kit().record().text_of(recorded(frame, "##empty")) == "Search entities");
        CHECK(frame.kit().record().text_of(recorded(frame, "##full")) == "World");
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("text_field - placeholderRole is the placeholder's role at rest and editing, never the value's") {
        // The Assets import field: a path in MONO whose placeholder is a sentence in BODY, as the filter's beside it.
        kit_test::kit_test_frame frame;
        const theme &midnight = kit_test::builtin("Midnight");
        const std::array<std::filesystem::path, 1> folders = {editor_test::bundled_font_folder()};
        CONJURE_REQUIRE_OK(frame.kit().type().try_rebuild(midnight, 1.0f, folders));
        constexpr std::string_view SENTENCE = "Path of a file to import";
        const rect bounds = rect::at(math::vec2(20.0f, 40.0f), math::vec2(320.0f, 22.0f));
        // The width of what the field drew in a colour (its glyphs' extent).
        u32 id = 0;
        const auto drawn = [&](std::string &value, const text_field_props &props, colour_token ink) {
            const ImGuiWindow *window = frame.frame([&] {
                id = field_id("path");
                (void) text_field("path", value, props, bounds);
            });
            return kit_test::vertex_bounds(kit_test::window_draw_list(window), colour_of(frame, ink)).width();
        };
        std::string empty = {};
        const f32 inBody = drawn(empty, {.placeholder = SENTENCE, .role = type_role::BODY}, colour_token::FAINT);
        const f32 inMono = drawn(empty, {.placeholder = SENTENCE, .role = type_role::MONO}, colour_token::FAINT);
        REQUIRE(inBody > 0.0f);
        REQUIRE(inMono > 0.0f);
        REQUIRE(inBody != inMono);
        const text_field_props path = {
          .placeholder = SENTENCE,
          .role = type_role::MONO,
          .placeholderRole = type_role::BODY,
        };
        CHECK(drawn(empty, path, colour_token::FAINT) == inBody);

        // While an edit of the empty field runs, the placeholder keeps its role too.
        text_field_props focused = path;
        focused.takeFocus = true;
        (void) drawn(empty, focused, colour_token::FAINT);
        REQUIRE(frame.kit().edits().owns(id));
        CHECK(drawn(empty, path, colour_token::FAINT) == inBody);
        tap(ImGuiKey_Escape, [&] {
            (void) drawn(empty, path, colour_token::FAINT);
        });
        REQUIRE_FALSE(frame.kit().edits().owns(id));

        // A value is drawn in the field's role, never the placeholder's.
        std::string typed(SENTENCE);
        const f32 valueInMono = drawn(typed, {.placeholder = SENTENCE, .role = type_role::MONO}, colour_token::STRONG);
        REQUIRE(valueInMono > 0.0f);
        CHECK(drawn(typed, path, colour_token::STRONG) == valueInMono);
        CHECK(drawn(typed, path, colour_token::FAINT) == 0.0f);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("text_field - #469 a suffix stands after the value at rest and is no part of it") {
        kit_test::kit_test_frame frame;
        // The bundled fonts: fixed metrics give a text its size but draw no letters.
        const theme &midnight = kit_test::builtin("Midnight");
        const std::array<std::filesystem::path, 1> folders = {editor_test::bundled_font_folder()};
        CONJURE_REQUIRE_OK(frame.kit().type().try_rebuild(midnight, 1.0f, folders));
        const rect bounds = rect::at(math::vec2(20.0f, 40.0f), math::vec2(320.0f, 26.0f));
        std::string value = "/games";
        std::string_view suffix = "/My Game";
        u32 id = 0;
        const auto faint = [&](bool takeFocus = false) {
            const ImGuiWindow *window = frame.frame([&] {
                id = field_id("location");
                const text_field_props props = {.role = type_role::MONO, .takeFocus = takeFocus, .suffix = suffix};
                (void) text_field("location", value, props, bounds);
            });
            return kit_test::vertex_bounds(kit_test::window_draw_list(window), colour_of(frame, colour_token::FAINT));
        };
        (void) faint();
        const rect shown = faint();
        REQUIRE(shown.width() > 0.0f);
        // Straight after the value, as wide as the metrics say, inside the field.
        const f32 valueEnd = bounds.min.x + frame.kit().tokens().px(metric::PAD_FIELD) +
          frame.kit().metrics().measure(type_role::MONO, value).x;
        CHECK(shown.min.x >= valueEnd - 1.0f);
        CHECK(shown.min.x <= valueEnd + 6.0f);
        CHECK(shown.max.x <= bounds.max.x);
        // The record holds the value alone, and the value is what it was.
        CHECK(frame.kit().record().text_of(recorded(frame, "##location")) == "/games");
        CHECK(value == "/games");
        // While the field is edited the suffix is away: what is typed stands alone.
        (void) faint(true);
        REQUIRE(frame.kit().edits().owns(id));
        CHECK(faint().width() == 0.0f);
        tap(ImGuiKey_Escape, [&] {
            (void) faint();
        });
        REQUIRE_FALSE(frame.kit().edits().owns(id));
        CHECK(faint().width() > 0.0f);
        // Without one, and after a value that fills the field, nothing is drawn in its colour.
        suffix = {};
        CHECK(faint().width() == 0.0f);
        suffix = "/My Game";
        value = std::string(200, 'a');
        CHECK(faint().width() == 0.0f);
    }

    TEST_CASE("text_field - disabled it never edits, read-only it selects but never changes") {
        kit_test::kit_test_frame frame;
        std::string value = "guid 3c1f9e07";
        edit_log disabledLog = {};
        edit_log readOnlyLog = {};
        u32 readOnlyId = 0;
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                {
                    const disabled_scope disabled(true);
                    disabledLog.add(text_field("disabled", value, {}, rect::at(math::vec2(20.0f, 20.0f),
                      math::vec2(200.0f, 22.0f))));
                }
                readOnlyId = field_id("read_only");
                readOnlyLog.add(text_field("read_only", value, {.marks = field_mark_flags::READ_ONLY},
                  rect::at(math::vec2(20.0f, 60.0f), math::vec2(200.0f, 22.0f))));
            });
        };
        frame.set_mouse(math::vec2(100.0f, 30.0f), false);
        draw();
        draw();
        frame.set_mouse(math::vec2(100.0f, 30.0f), true);
        draw();
        frame.set_mouse(math::vec2(100.0f, 30.0f), false);
        draw();
        CHECK(disabledLog == edit_log{});
        CHECK(ImGui::GetMouseCursor() == ImGuiMouseCursor_Arrow);
        CHECK(recorded(frame, "##disabled").text == colour_token::DISABLED_TEXT);
        CHECK(recorded(frame, "##disabled").line == colour_token::DISABLED_LINE);
        CHECK(recorded(frame, "##disabled").has(item_state_flags::DISABLED));

        enter_on(readOnlyId);
        draw();
        draw();
        CHECK(readOnlyLog.started == 1);
        kit_test::type_text("zz");
        draw();
        tap(ImGuiKey_Enter, draw);
        CHECK(readOnlyLog.committed == 0);
        CHECK(readOnlyLog.cancelled == 1);
        CHECK(value == "guid 3c1f9e07");
    }

    TEST_CASE("text_field - a key longer than MAX_FIELD_KEY asserts") {
        kit_test::kit_test_frame frame;
        std::string value = {};
        const std::string key(200, 'k');
        (void) frame.frame([&] {
            CONJURE_CHECK_ASSERTS((void) text_field(key, value));
        });
    }

    TEST_CASE("search_field - hovering the placeholder requests text input without taking a resize cursor or focus") {
        kit_test::kit_test_frame frame;
        frame.kit().set_canary_enabled(true);
        (void) frame.frame([] {});
        kit_test::kit_probe_scope probe;
        std::string value = {};
        const rect bounds = rect::at(math::vec2(20.0f, 20.0f), math::vec2(200.0f, 26.0f));
        frame.set_mouse(bounds.centre(), false);
        for (const bool resizing : {false, true}) {
            (void) frame.frame([&] {
                const stock_canary_scope canary;
                if (resizing) {
                    ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
                }
                const edit_result result = search_field("filter", value, {.placeholder = "Filter components"}, bounds);
                CHECK_FALSE(result.started);
                CHECK_FALSE(result.changed);
            });
            CHECK(ImGui::GetMouseCursor() == (resizing ? ImGuiMouseCursor_ResizeEW : ImGuiMouseCursor_TextInput));
            CHECK(frame.kit().edits().owner() == 0);
            CHECK(frame.last_canary().vertices == 0);
            CHECK(probe.stock_items() == 0);
        }
    }

    TEST_CASE("search_field - a 12 px search icon in faint after PAD_SEARCH, without an icon, the console's filter") {
        kit_test::kit_test_frame frame;
        std::string search = {};
        std::string filter = {};
        const rect searchBounds = rect::at(math::vec2(8.0f, 8.0f), math::vec2(246.0f, 26.0f));
        const ImGuiWindow *window = frame.frame([&] {
            (void) search_field("search", search, {.placeholder = "Search entities"}, searchBounds);
        });
        const record_item &item = recorded(frame, "##search");
        CHECK(item.kind == widget_kind::SEARCH_FIELD);
        CHECK(item.bounds == searchBounds);
        CHECK(item.text == colour_token::BODY_TEXT);
        const ImDrawList &drawList = kit_test::window_draw_list(window);
        const rect icon = kit_test::vertex_bounds(drawList, colour_of(frame, colour_token::FAINT));
        CHECK(icon.min.x >= searchBounds.min.x + 8.0f - 1.0f);
        CHECK(icon.max.x <= searchBounds.min.x + 8.0f + 12.0f + 1.0f);
        const search_field_props console = {.placeholder = "Filter", .icon = {}, .height = field_height::SMALL};
        const ImGuiWindow *filterWindow = frame.frame([&] {
            (void) search_field("filter", filter, console);
        });
        CHECK(recorded(frame, "##filter").bounds.height() == 22.0f);
        const ImDrawList &filterList = kit_test::window_draw_list(filterWindow);
        CHECK(kit_test::count_vertices(filterList, colour_of(frame, colour_token::FAINT)) == 0);
    }

    TEST_CASE("fields - disabled in High contrast: dimmed edges, values, hints and axis tags, none of the rest look") {
        kit_test::kit_test_frame frame;
        frame.kit().apply_theme(kit_test::builtin("High contrast"));
        std::string text = "World";
        std::string search = {};
        std::string asset = "cell_open";
        f64 number = 1.5;
        std::array<f32, 3> position = {1.0f, 2.0f, 3.0f};
        theme_colour swatch = {0xd6, 0xdb, 0xe3, 0xff};
        // One field per row, 40 px apart.
        const auto row = [](f32 index, f32 width, f32 height) {
            return rect::at(math::vec2(20.0f, 20.0f + 40.0f * index), math::vec2(width, height));
        };
        const dropdown_props space = {.value = "World", .look = dropdown_look::FIELD};
        const auto draw = [&](bool disabled) {
            return frame.frame([&] {
                const disabled_scope off(disabled);
                (void) text_field("text", text, {}, row(0.0f, 200.0f, 22.0f));
                (void) search_field("search", search, {.placeholder = "Search entities"}, row(1.0f, 200.0f, 26.0f));
                (void) number_field("number", number, {}, row(2.0f, 80.0f, 22.0f));
                (void) vector_field("position", position, {}, row(3.0f, 198.0f, 22.0f));
                (void) colour_swatch("colour", swatch, {}, row(4.0f, 80.0f, 22.0f));
                (void) asset_slot("texture", asset, {}, row(5.0f, 200.0f, 22.0f));
                (void) dropdown("space", space, row(6.0f, 120.0f, 22.0f));
            });
        };
        const theme_colour edge = colour_of(frame, colour_token::CONTROL_LINE);
        const theme_colour faint = colour_of(frame, colour_token::FAINT);
        const theme_colour axisX = colour_of(frame, colour_token::AXIS_X);
        const theme_colour dimText = colour_of(frame, colour_token::DISABLED_TEXT);
        const theme_colour dimEdge = colour_of(frame, colour_token::DISABLED_LINE);
        const ImDrawList &rest = kit_test::window_draw_list(draw(false));
        CHECK(kit_test::count_vertices(rest, edge) > 0);
        CHECK(kit_test::count_vertices(rest, faint) > 0);
        CHECK(kit_test::count_vertices(rest, axisX) > 0);
        CHECK(kit_test::count_vertices(rest, dimEdge) == 0);

        // Disabled: every edge, the search icon and the axis tags' look are dimmed or gone (the test frame bakes no
        // fonts, so the record says what the texts are drawn in).
        const ImDrawList &disabled = kit_test::window_draw_list(draw(true));
        CHECK(kit_test::count_vertices(disabled, edge) == 0);
        CHECK(kit_test::count_vertices(disabled, faint) == 0);
        CHECK(kit_test::count_vertices(disabled, axisX) == 0);
        CHECK(kit_test::count_vertices(disabled, dimEdge) > 0);
        CHECK(kit_test::count_vertices(disabled, dimText) > 0);
        for (const std::string_view key : {"##text", "##search", "##number", "##x", "colour", "texture", "space"}) {
            CAPTURE(key);
            const record_item &item = recorded(frame, key);
            CHECK(item.has(item_state_flags::DISABLED));
            CHECK(item.line == colour_token::DISABLED_LINE);
        }
        for (const std::string_view key : {"##text", "##search", "##number", "##x", "space"}) {
            CAPTURE(key);
            CHECK(recorded(frame, key).text == colour_token::DISABLED_TEXT);
        }
    }

    TEST_CASE("format_number and parse_number - shortest exact texts, fixed decimals and the C15 spellings") {
        std::array<char, 64> buffer = {};
        CHECK(format_number(1.25, -1, false, buffer) == "1.25");
        CHECK(format_number(static_cast<f64>(0.9f), -1, true, buffer) == "0.9");
        CHECK(format_number(static_cast<f64>(0.9f), -1, false, buffer) == "0.8999999761581421");
        CHECK(format_number(1.23456789, -1, false, buffer) == "1.23456789");
        CHECK(format_number(-0.0, -1, false, buffer) == "0");
        CHECK(format_number(1.23456, 3, false, buffer) == "1.235");
        CHECK(format_number(2.0, 2, true, buffer) == "2.00");
        CHECK(format_number(std::numeric_limits<f64>::infinity(), -1, false, buffer) == "inf");
        CHECK(format_number(-std::numeric_limits<f64>::infinity(), 3, true, buffer) == "-inf");
        CHECK(format_number(std::numeric_limits<f64>::quiet_NaN(), -1, false, buffer) == "nan");
        std::array<char, 2> tiny = {};
        CHECK(format_number(123.0, -1, false, tiny).empty());
        CHECK(format_number(std::numeric_limits<f64>::infinity(), -1, false, tiny).empty());

        CHECK(parse_number("1.5") == std::optional<f64>(1.5));
        CHECK(parse_number("  -2.25 ") == std::optional<f64>(-2.25));
        CHECK(parse_number("+3") == std::optional<f64>(3.0));
        CHECK(parse_number("1e3") == std::optional<f64>(1000.0));
        CHECK(parse_number("inf") == std::optional<f64>(std::numeric_limits<f64>::infinity()));
        CHECK(parse_number("-inf") == std::optional<f64>(-std::numeric_limits<f64>::infinity()));
        CHECK(parse_number("Infinity") == std::optional<f64>(std::numeric_limits<f64>::infinity()));
        const std::optional<f64> nan = parse_number("nan");
        REQUIRE(nan.has_value());
        CHECK(std::isnan(*nan));
        for (const std::string_view bad : {"", " ", "abc", "1.5x", "+-1", "++1", "1,5", "--1"}) {
            CAPTURE(bad);
            CHECK_FALSE(parse_number(bad).has_value());
        }
    }

    TEST_CASE("number_field - only a held mouse scrub requests the pointer, starting at the press (#494)") {
        kit_test::kit_test_frame frame;
        i32 value = 0;
        edit_log log = {};
        const math::vec2 point(40.0f, 111.0f);
        const rect bounds = rect::at(math::vec2(20.0f, 100.0f), math::vec2(100.0f, 22.0f));
        const auto draw = [&] {
            (void) frame.frame([&] {
                log.add(number_field("count", value, {.speed = 1.0}, bounds));
            });
        };
        auto &session = frame.kit().edits();
        SUBCASE("Enter edits the text without asking for a mouse lock") {
            draw();
            enter_on(recorded(frame, "##count").id);
            draw();
            CHECK(session.owns(recorded(frame, "##count").id));
        }
        const auto start = [&] {
            press(frame, point, draw);
            REQUIRE(session.number_press(false) == point);
            CHECK(log == edit_log{});
        };
        SUBCASE("click in place begins text input") {
            start();
            release(frame, point, draw);
            CHECK(session.owns(recorded(frame, "##count").id));
        }
        SUBCASE("Escape before the first change ends the hold") {
            start();
            tap(ImGuiKey_Escape, draw);
            CHECK(log == edit_log{});
        }
        SUBCASE("the field disappears") {
            start();
            (void) frame.frame([] {});
        }
        SUBCASE("a single drag continues outside either edge") {
            start();
            frame.set_mouse(math::vec2(8192.0f, point.y), true);
            draw();
            CHECK(value > 0);
            CHECK_FALSE(session.number_press(false).has_value());
            CHECK(session.number_press(true) == point);
            const u64 drag = drag_of_frame();
            REQUIRE(drag != 0);
            frame.set_mouse(math::vec2(-8192.0f, point.y), true);
            draw();
            CHECK(value < 0);
            CHECK(drag_of_frame() == drag);
            CHECK(session.number_press(true) == point);
            release(frame, math::vec2(-8192.0f, point.y), draw);
            CHECK(log.started == 1);
            CHECK(log.committed == 1);
        }
        CHECK_FALSE(session.number_press(true).has_value());
    }

    TEST_CASE("number_field - shows the shortest exact text, a drag changes it live and commits once at release") {
        kit_test::kit_test_frame frame;
        f32 value = 1.0f;
        edit_log log = {};
        const rect bounds = rect::at(math::vec2(20.0f, 100.0f), math::vec2(100.0f, 22.0f));
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                log.add(number_field("speed", value, {}, bounds));
            });
        };
        frame.set_mouse(math::vec2(40.0f, 111.0f), false);
        draw();
        draw();
        CHECK(frame.kit().record().text_of(recorded(frame, "##speed")) == "1");
        const record_item &rest = recorded(frame, "##speed");
        CHECK(rest.kind == widget_kind::NUMBER_FIELD);
        CHECK(rest.role == type_role::MONO);
        frame.set_mouse(math::vec2(40.0f, 111.0f), true);
        draw();
        CHECK(log == edit_log{});
        CHECK(recorded(frame, "##speed").line == colour_token::ACCENT);
        frame.set_mouse(math::vec2(90.0f, 111.0f), true);
        draw();
        CHECK(log.started == 1);
        CHECK(log.changed == 1);
        CHECK(value == doctest::Approx(1.5f));
        frame.set_mouse(math::vec2(100.0f, 111.0f), true);
        draw();
        CHECK(log.changed == 2);
        CHECK(value == doctest::Approx(1.6f));
        CHECK(frame.kit().record().text_of(recorded(frame, "##speed")) == "1.6");
        frame.set_mouse(math::vec2(100.0f, 111.0f), false);
        draw();
        CHECK(log == edit_log{1, 2, 1, 0});
        CHECK_FALSE(frame.kit().edits().dragging(recorded(frame, "##speed").id));
        draw();
        CHECK(log == edit_log{1, 2, 1, 0});
    }

    TEST_CASE("drag_of_frame - one number for all of a drag, another for the next, none for a typed value") {
        kit_test::kit_test_frame frame;
        f32 first = 1.0f;
        f32 second = 1.0f;
        std::vector<u64> numbers = {};      // of the frames in which a value changed
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                const math::vec2 before(first, second);
                const math::vec2 size(100.0f, 22.0f);
                (void) number_field("first", first, {}, rect::at(math::vec2(20.0f, 100.0f), size));
                (void) number_field("second", second, {}, rect::at(math::vec2(20.0f, 130.0f), size));
                if (before != math::vec2(first, second)) {
                    numbers.push_back(drag_of_frame());
                } else {
                    CHECK(drag_of_frame() == 0);
                }
            });
        };
        const auto drag = [&](f32 x0, f32 y) {
            press(frame, math::vec2(x0, y), draw);
            for (const f32 x : {90.0f, 100.0f, 110.0f}) {
                frame.set_mouse(math::vec2(x, y), true);
                draw();
            }
            release(frame, math::vec2(110.0f, y), draw);
        };
        drag(40.0f, 111.0f);
        drag(60.0f, 111.0f);        // away from the first press, so it is no double click
        drag(40.0f, 141.0f);
        REQUIRE(numbers.size() == 9);
        CHECK(numbers[0] != 0);
        for (usize index = 0; index < numbers.size(); ++index) {
            CAPTURE(index);
            CHECK(numbers[index] == numbers[index / 3 * 3]);
        }
        CHECK(numbers[3] != numbers[0]);
        CHECK(numbers[6] != numbers[3]);

        numbers.clear();
        ImGui::ActivateItemByID(recorded(frame, "##first").id);
        ImGui::GetCurrentContext()->NavNextActivateFlags = ImGuiActivateFlags_PreferInput;
        draw();
        draw();
        kit_test::type_text("7");
        draw();
        kit_test::key(ImGuiKey_Enter, true);
        draw();
        kit_test::key(ImGuiKey_Enter, false);
        draw();
        CHECK(first == 7.0f);
        CHECK(numbers == std::vector<u64>{0});
    }

    TEST_CASE("regression - a number field shows the scrub arrows at rest and through a drag, the I-beam in its edit") {
        kit_test::kit_test_frame frame;
        f32 value = 1.0f;
        u32 id = 0;
        const rect bounds = rect::at(math::vec2(20.0f, 100.0f), math::vec2(100.0f, 22.0f));
        const math::vec2 inside(40.0f, 111.0f);
        const math::vec2 away(300.0f, 300.0f);
        const auto draw = [&](field_mark_flags marks, bool disabled, bool covered) {
            (void) frame.frame([&] {
                id = field_id("speed");
                {
                    const disabled_scope off(disabled);
                    (void) number_field("speed", value, {.marks = marks}, bounds);
                }
                if (covered) {
                    ImGui::SetNextWindowPos(ImVec2(inside.x - 10.0f, inside.y - 10.0f));
                    ImGui::SetNextWindowSize(ImVec2(40.0f, 20.0f));
                    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings;
                    (void) ImGui::Begin("Cover", nullptr, flags);
                    ImGui::End();
                }
            });
        };
        const auto plain = [&] {
            draw(field_mark_flags::NONE, false, false);
        };
        constexpr field_mark_flags NONE = field_mark_flags::NONE;
        frame.set_mouse(inside, false);
        plain();
        plain();
        CHECK(ImGui::GetMouseCursor() == ImGuiMouseCursor_ResizeEW);
        // Pressed, then dragged out of the field: the scrub keeps its arrows wherever the pointer goes.
        frame.set_mouse(inside, true);
        plain();
        CHECK(ImGui::GetMouseCursor() == ImGuiMouseCursor_ResizeEW);
        frame.set_mouse(away, true);
        plain();
        CHECK(frame.kit().edits().dragging(id));
        CHECK(ImGui::GetMouseCursor() == ImGuiMouseCursor_ResizeEW);
        frame.set_mouse(away, false);
        plain();
        plain();
        CHECK(ImGui::GetMouseCursor() == ImGuiMouseCursor_Arrow);
        // Disabled or under another window: nothing. Read-only: the I-beam, as its click edits the text to copy it.
        frame.set_mouse(inside, false);
        draw(NONE, true, false);
        draw(NONE, true, false);
        CHECK(ImGui::GetMouseCursor() == ImGuiMouseCursor_Arrow);
        draw(NONE, false, true);
        draw(NONE, false, true);
        CHECK(ImGui::GetMouseCursor() == ImGuiMouseCursor_Arrow);
        draw(field_mark_flags::READ_ONLY, false, false);
        draw(field_mark_flags::READ_ONLY, false, false);
        CHECK(ImGui::GetMouseCursor() == ImGuiMouseCursor_TextInput);
        // In its text edit, the I-beam over it, and nothing away from it.
        plain();
        enter_on(id);
        plain();
        plain();
        REQUIRE(frame.kit().edits().owns(id));
        CHECK(ImGui::GetMouseCursor() == ImGuiMouseCursor_TextInput);
        frame.set_mouse(away, false);
        plain();
        CHECK(frame.kit().edits().owns(id));
        CHECK(ImGui::GetMouseCursor() == ImGuiMouseCursor_Arrow);
    }

    TEST_CASE("regression - a colour swatch shows the hand where a click opens its picker, forbidden when disabled") {
        // #331: a swatch's click opens its picker as a button-look dropdown's opens its menu, so it shows the hand; a
        // read-only or mixed one opens nothing and keeps the arrow. Both overloads (bytes and float channels).
        kit_test::kit_test_frame frame;
        theme_colour value = {0x40, 0x80, 0xc0, 0xff};
        std::array<f32, 4> channels = {0.25f, 0.5f, 0.75f, 1.0f};
        const rect bytes = rect::at(math::vec2(20.0f, 60.0f), math::vec2(120.0f, 22.0f));
        const rect floats = rect::at(math::vec2(20.0f, 120.0f), math::vec2(120.0f, 22.0f));
        const auto pointer = [&](const rect &over, field_mark_flags marks, bool disabled, bool covered) {
            const math::vec2 at = over.centre();
            frame.set_mouse(at, false);
            for (int pass = 0; pass < 2; ++pass) {
                (void) frame.frame([&] {
                    {
                        const disabled_scope off(disabled);
                        (void) colour_swatch("bytes", value, {.marks = marks}, bytes);
                        (void) colour_swatch("floats", channels, {.marks = marks}, floats);
                    }
                    if (covered) {
                        ImGui::SetNextWindowPos(ImVec2(at.x - 10.0f, at.y - 10.0f));
                        ImGui::SetNextWindowSize(ImVec2(20.0f, 20.0f));
                        const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings;
                        (void) ImGui::Begin("Cover", nullptr, flags);
                        ImGui::End();
                    }
                });
            }
            return ImGui::GetMouseCursor();
        };
        constexpr field_mark_flags NONE = field_mark_flags::NONE;
        for (const rect &over : {bytes, floats}) {
            CAPTURE(over.min.y);
            CHECK(pointer(over, NONE, false, false) == ImGuiMouseCursor_Hand);
            CHECK(pointer(over, NONE, true, false) == ImGuiMouseCursor_NotAllowed);
            CHECK(pointer(over, field_mark_flags::READ_ONLY, false, false) == ImGuiMouseCursor_Arrow);
            CHECK(pointer(over, field_mark_flags::MIXED, false, false) == ImGuiMouseCursor_Arrow);
            CHECK(pointer(over, NONE, false, true) == ImGuiMouseCursor_Arrow);
        }
        // Away from both: the arrow.
        CHECK(pointer(rect::at(math::vec2(400.0f, 400.0f), math::vec2(10.0f, 10.0f)), NONE, false, false) ==
          ImGuiMouseCursor_Arrow);
    }

    TEST_CASE("number_field - Escape during a drag puts the start value back and cancels") {
        kit_test::kit_test_frame frame;
        f64 value = -1.25;
        edit_log log = {};
        const rect bounds = rect::at(math::vec2(20.0f, 100.0f), math::vec2(100.0f, 22.0f));
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                log.add(number_field("position", value, {}, bounds));
            });
        };
        frame.set_mouse(math::vec2(40.0f, 111.0f), false);
        draw();
        draw();
        frame.set_mouse(math::vec2(40.0f, 111.0f), true);
        draw();
        frame.set_mouse(math::vec2(140.0f, 111.0f), true);
        draw();
        CHECK(value == doctest::Approx(-0.25));
        kit_test::key(ImGuiKey_Escape, true);
        draw();
        kit_test::key(ImGuiKey_Escape, false);
        CHECK(value == -1.25);
        CHECK(log.started == 1);
        CHECK(log.cancelled == 1);
        CHECK(log.committed == 0);
        frame.set_mouse(math::vec2(140.0f, 111.0f), false);
        draw();
        CHECK(value == -1.25);
        CHECK(log.committed == 0);
    }

    TEST_CASE("number_field - a click without a drag edits the text, parsed by from_chars, with inf, -inf and nan") {
        kit_test::kit_test_frame frame;
        f64 value = 1.23456789;
        edit_log log = {};
        u32 id = 0;
        const rect bounds = rect::at(math::vec2(20.0f, 100.0f), math::vec2(100.0f, 22.0f));
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                id = field_id("value");
                log.add(number_field("value", value, {}, bounds));
            });
        };
        frame.set_mouse(math::vec2(40.0f, 111.0f), false);
        draw();
        draw();
        frame.set_mouse(math::vec2(40.0f, 111.0f), true);
        draw();
        frame.set_mouse(math::vec2(40.0f, 111.0f), false);
        draw();
        CHECK(log.started == 1);
        // The edit starts from the shortest text that reads back exactly, all selected.
        CHECK(frame.kit().edits().buffer() == "1.23456789");
        kit_test::type_text("inf");
        draw();
        tap(ImGuiKey_Enter, draw);
        CHECK(log.committed == 1);
        CHECK(std::isinf(value));
        CHECK(value > 0.0);

        const auto type_and_enter = [&](const char *text) {
            enter_on(id);
            draw();
            draw();
            kit_test::type_text(text);
            draw();
            tap(ImGuiKey_Enter, draw);
        };
        type_and_enter("-inf");
        CHECK(log.committed == 2);
        CHECK(std::isinf(value));
        CHECK(value < 0.0);
        type_and_enter("nan");
        CHECK(log.committed == 3);
        CHECK(std::isnan(value));
        type_and_enter("  2.5 ");
        CHECK(value == 2.5);
        // Text that is no number cancels and keeps the value.
        type_and_enter("abc");
        CHECK(log.cancelled == 1);
        CHECK(value == 2.5);
        // Escape restores the exact value (TempInputScalar would have rounded it to its format).
        value = 1.23456;
        enter_on(id);
        draw();
        draw();
        kit_test::type_text("9");
        draw();
        tap(ImGuiKey_Escape, draw);
        CHECK(value == 1.23456);
        CHECK(log.cancelled == 2);
    }

    TEST_CASE("reference_field - Tab stops at it and leaves its name in place, Enter starts typing") {
        kit_test::kit_test_frame frame;
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        f32 number = 1.0f;
        std::string guid = "12";
        edit_log log = {};
        u32 numberId = 0;
        u32 targetId = 0;
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                numberId = field_id("number");
                targetId = field_id("target");
                (void) number_field(
                  "number", number, {}, rect::at(math::vec2(20.0f, 100.0f), math::vec2(100.0f, 22.0f))
                );
                log.add(reference_field(
                  "target", guid, {.display = "Board"}, rect::at(math::vec2(140.0f, 100.0f), math::vec2(100.0f, 22.0f))
                ));
            });
        };
        draw();
        draw();
        enter_on(numberId);
        draw();
        draw();
        tap(ImGuiKey_Tab, draw);
        draw();
        CHECK(ImGui::GetCurrentContext()->NavId == targetId);
        CHECK(active_id() != targetId);
        CHECK(log.started == 0);
        tap(ImGuiKey_Enter, draw);
        draw();
        CHECK(active_id() == targetId);
        CHECK(log.started == 1);
    }

    TEST_CASE("fields - Tab and Shift+Tab go to the next field and open it for typing, with its whole text selected") {
        // The maintainer's report: after a value in Scale's X, Tab only outlined Y, and typing needed a click.
        kit_test::kit_test_frame frame;
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        f32 first = 1.0f;
        i32 second = 1;
        std::string name = "Crate";
        edit_log firstLog = {};
        edit_log secondLog = {};
        edit_log nameLog = {};
        u32 firstId = 0;
        u32 secondId = 0;
        u32 nameId = 0;
        const auto area = [](f32 left) {
            return rect::at(math::vec2(left, 100.0f), math::vec2(100.0f, 22.0f));
        };
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                firstId = field_id("first");
                secondId = field_id("second");
                nameId = field_id("name");
                firstLog.add(number_field("first", first, {}, area(20.0f)));
                secondLog.add(number_field("second", second, {}, area(140.0f)));
                nameLog.add(text_field("name", name, {}, area(260.0f)));
            });
        };
        const auto tab = [&draw] {
            tap(ImGuiKey_Tab, draw);
            draw();
        };
        draw();
        draw();
        enter_on(firstId);
        draw();
        draw();
        kit_test::type_text("2.5");
        draw();
        tab();
        CHECK(first == 2.5f);
        CHECK(firstLog.committed == 1);
        REQUIRE(active_id() == secondId);
        CHECK(secondLog.started == 1);
        // Typing replaces the number, since all of it is selected.
        kit_test::type_text("7");
        draw();
        tab();
        CHECK(second == 7);
        CHECK(secondLog.committed == 1);
        REQUIRE(active_id() == nameId);
        kit_test::type_text("Barrel");
        draw();
        kit_test::key(ImGuiMod_Shift, true);
        tab();
        kit_test::key(ImGuiMod_Shift, false);
        draw();
        CHECK(name == "Barrel");
        REQUIRE(active_id() == secondId);
        // Passing through changes nothing.
        tap(ImGuiKey_Escape, draw);
        CHECK(second == 7);
        CHECK(secondLog.committed == 1);
    }

    TEST_CASE("number_field - an edit that ends with a text that is no number says so, no other end does") {
        kit_test::kit_test_frame frame;
        f64 value = 2.5;
        u32 refused = 0;
        u32 cancelled = 0;
        u32 id = 0;
        const rect bounds = rect::at(math::vec2(20.0f, 100.0f), math::vec2(100.0f, 22.0f));
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                id = field_id("value");
                const edit_result result = number_field("value", value, {}, bounds);
                refused += result.refused ? 1 : 0;
                cancelled += result.cancelled ? 1 : 0;
            });
        };
        const auto type_and_press = [&](const char *text, ImGuiKey key) {
            enter_on(id);
            draw();
            draw();
            kit_test::type_text(text);
            draw();
            tap(key, draw);
        };
        draw();
        type_and_press("8 GiB", ImGuiKey_Enter);
        CHECK(refused == 1);
        CHECK(cancelled == 1);
        CHECK(value == 2.5);
        // The same number, another one, and a text that was given up.
        type_and_press("2.5", ImGuiKey_Enter);
        type_and_press("4", ImGuiKey_Enter);
        CHECK(value == 4.0);
        type_and_press("8 GiB", ImGuiKey_Escape);
        CHECK(value == 4.0);
        CHECK(refused == 1);
    }

    TEST_CASE("number_field - a press drags until released, Ctrl+click and a double click edit the text at once") {
        kit_test::kit_test_frame frame;
        f64 value = 4.0;
        edit_log log = {};
        u32 id = 0;
        const rect bounds = rect::at(math::vec2(20.0f, 100.0f), math::vec2(100.0f, 22.0f));
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                id = field_id("value");
                log.add(number_field("value", value, {}, bounds));
            });
        };
        frame.set_mouse(math::vec2(40.0f, 111.0f), false);
        draw();
        draw();
        // A plain press only takes the item for a drag.
        frame.set_mouse(math::vec2(40.0f, 111.0f), true);
        draw();
        CHECK(log.started == 0);
        CHECK_FALSE(frame.kit().edits().owns(id));
        // Dragged and released, then pressed again at once where it was first pressed: a double click.
        frame.set_mouse(math::vec2(50.0f, 111.0f), true);
        draw();
        frame.set_mouse(math::vec2(50.0f, 111.0f), false);
        draw();
        CHECK(log == edit_log{1, 1, 1, 0});
        frame.set_mouse(math::vec2(40.0f, 111.0f), true);
        draw();
        CHECK(log.started == 2);
        CHECK(frame.kit().edits().owns(id));
        frame.set_mouse(math::vec2(40.0f, 111.0f), false);
        draw();
        tap(ImGuiKey_Escape, draw);
        CHECK(log.cancelled == 1);

        // Ctrl+click edits the text on the press.
        wait(draw);
        kit_test::key(ImGuiMod_Ctrl, true);
        frame.set_mouse(math::vec2(40.0f, 111.0f), true);
        draw();
        CHECK(log.started == 3);
        CHECK(frame.kit().edits().owns(id));
        kit_test::key(ImGuiMod_Ctrl, false);
        frame.set_mouse(math::vec2(40.0f, 111.0f), false);
        draw();
        tap(ImGuiKey_Escape, draw);
        CHECK(log.cancelled == 2);
    }

    TEST_CASE("number_field - integers drag in whole steps, refuse fractions, and the limits clamp both") {
        kit_test::kit_test_frame frame;
        i32 value = 2;
        edit_log log = {};
        u32 id = 0;
        const number_field_props props = {.speed = 0.1, .minimum = 0.0, .maximum = 10.0};
        const rect bounds = rect::at(math::vec2(20.0f, 100.0f), math::vec2(60.0f, 22.0f));
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                id = field_id("adjacent");
                log.add(number_field("adjacent", value, props, bounds));
            });
        };
        frame.set_mouse(math::vec2(30.0f, 111.0f), false);
        draw();
        draw();
        CHECK(frame.kit().record().text_of(recorded(frame, "##adjacent")) == "2");
        frame.set_mouse(math::vec2(30.0f, 111.0f), true);
        draw();
        frame.set_mouse(math::vec2(80.0f, 111.0f), true);
        draw();
        CHECK(value == 7);
        frame.set_mouse(math::vec2(300.0f, 111.0f), true);
        draw();
        CHECK(value == 10);
        frame.set_mouse(math::vec2(300.0f, 111.0f), false);
        draw();
        CHECK(log.committed == 1);

        const auto type_and_enter = [&](const char *text) {
            enter_on(id);
            draw();
            draw();
            kit_test::type_text(text);
            draw();
            tap(ImGuiKey_Enter, draw);
        };
        type_and_enter("2.5");
        CHECK(value == 10);
        CHECK(log.cancelled == 1);
        type_and_enter("-4");
        CHECK(value == 0);
        type_and_enter("6.0");
        CHECK(value == 6);
        type_and_enter("99999999999");
        CHECK(value == 10);

        // A 64-bit field takes what a 32-bit one refuses.
        i64 large = 0;
        u32 largeId = 0;
        const std::function<void()> drawLarge = [&] {
            (void) frame.frame([&] {
                largeId = field_id("large");
                (void) number_field("large", large);
            });
        };
        drawLarge();
        enter_on(largeId);
        drawLarge();
        drawLarge();
        kit_test::type_text("9000000000");
        drawLarge();
        tap(ImGuiKey_Enter, drawLarge);
        CHECK(large == 9000000000);
    }

    TEST_CASE("vector_field - four pixels separate the components and each edits alone") {
        const token_set tokens = make_token_set(kit_test::builtin("Midnight"));
        const rect values = rect::at(math::vec2(106.0f, 40.0f), math::vec2(189.0f, 22.0f));
        const row_arrangement placed = arrange_vector(3, values, tokens);
        REQUIRE(placed.count == 6);
        // The original 189 px slot shares the width left after two gaps.
        constexpr f32 STEP = 181.0f / 3.0f + 4.0f;
        constexpr f32 FIELD = 181.0f / 3.0f - 15.0f;
        CHECK(placed.box(0) == slot_box{106.0f, 15.0f});
        CHECK(placed.box(1) == slot_box{121.0f, FIELD});
        CHECK(placed.box(2) == slot_box{106.0f + STEP, 15.0f});
        CHECK(placed.box(3) == slot_box{106.0f + STEP + 15.0f, FIELD});
        CHECK(placed.box(5) == slot_box{106.0f + 2.0f * STEP + 15.0f, FIELD});
        CHECK(placed.box(5).end() == values.max.x);
        CHECK(placed.box(1).end() + 4.0f == placed.box(2).start);
        CHECK(placed.box(3).end() + 4.0f == placed.box(4).start);
        CHECK(placed.overflow == 0.0f);
        const rect full = rect::at(values.min, math::vec2(197.0f, 22.0f));
        CHECK(arrange_vector(3, full, tokens).box(3) == slot_box{188.0f, 48.0f});
        CHECK(arrange_vector(2, values, tokens).box(1).extent == 77.5f);
        // At 150 % the tag and gap scale and round as the metrics do.
        const token_set large = make_token_set(kit_test::builtin("Midnight"), 1.5f);
        const rect wideBounds = rect::at(math::vec2(0.0f, 0.0f), math::vec2(298.0f, 33.0f));
        const row_arrangement wide = arrange_vector(3, wideBounds, large);
        CHECK(wide.box(0).extent == 23.0f);
        CHECK(wide.box(2).start == 286.0f / 3.0f + 6.0f);
        CHECK(arrange_vector(1, values, tokens).count == 0);
        CHECK(arrange_vector(5, values, tokens).count == 0);

        kit_test::kit_test_frame frame;
        std::array<f32, 3> position = {-1.25f, -0.5f, 0.0f};
        edit_log log = {};
        u32 yId = 0;
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                {
                    const id_scope ids("position");
                    yId = field_id("y");
                }
                log.add(vector_field("position", position, {.marks = field_mark_flags::PERSISTED}, values));
            });
        };
        draw();
        const frame_record &record = frame.kit().record();
        CHECK(record.count(widget_kind::VECTOR_FIELD) == 1);
        CHECK(record.count(widget_kind::NUMBER_FIELD) == 3);
        const record_item *y = record.find_id(yId);
        REQUIRE(y != nullptr);
        CHECK(y->bounds.min == math::vec2(placed.box(3).start, 40.0f));
        CHECK(y->bounds.max == math::vec2(placed.box(3).end(), 62.0f));
        CHECK(y->line == colour_token::PERSIST);
        CHECK(record.text_of(*y) == "-0.5");
        CHECK(record.text_of(recorded(frame, "position")) == "X Y Z");
        frame.set_mouse(math::vec2(500.0f, 500.0f), false);
        const ImGuiWindow *window = frame.frame([&] {
            (void) vector_field("position", position, {}, values);
        });
        // The X tag: the axis colour across its 15 px, joined to its field.
        const ImDrawList &drawList = kit_test::window_draw_list(window);
        const rect tag = kit_test::vertex_bounds(drawList, colour_of(frame, colour_token::AXIS_X));
        CHECK(kit_test::near(tag, rect::at(math::vec2(106.0f, 40.0f), math::vec2(15.0f, 22.0f))));

        enter_on(yId);
        draw();
        draw();
        kit_test::type_text("0.75");
        draw();
        tap(ImGuiKey_Enter, draw);
        CHECK(log.committed == 1);
        CHECK(position == std::array<f32, 3>{-1.25f, 0.75f, 0.0f});
    }

    TEST_CASE("number_field - joined after a control on its left, it leaves their shared edge to that control") {
        // 3.16.12: the shared edge keeps the live control's colour, never a disabled field's dimmed one; the field's
        // own three other sides are its own. Read from the rasterised frame: the field's frame is clipped, not moved.
        kit_test::kit_test_frame frame;
        frame.kit().apply_theme(kit_test::builtin("High contrast"));
        const theme_colour edge = colour_of(frame, colour_token::CONTROL_LINE);
        const theme_colour dimmed = colour_of(frame, colour_token::DISABLED_LINE);
        const theme_colour persist = colour_of(frame, colour_token::PERSIST);
        const theme_colour focus = colour_of(frame, colour_token::FOCUS_RING);
        f64 value = 0.5;
        // A button rounding its left corners, the field overlapping its right edge by 1 px, then a second button
        // further down, drawn after the field, left of the shared column.
        const rect control = rect::at(math::vec2(20.0f, 20.0f), math::vec2(60.0f, 26.0f));
        const rect field = rect::at(math::vec2(79.0f, 20.0f), math::vec2(60.0f, 26.0f));
        const rect after = rect::at(math::vec2(20.0f, 60.0f), math::vec2(60.0f, 26.0f));
        constexpr u32 MIDDLE = 33;
        constexpr u32 SHARED = 79;
        const auto draw = [&](bool joined, bool disabled, field_mark_flags marks, item_state_flags look) {
            (void) frame.frame([&] {
                (void) button("control", {.label = "Snap", .corners = corner_flags::LEFT}, control);
                {
                    const disabled_scope off(disabled);
                    const state_preview_scope preview(look);
                    const number_field_props props = {
                      .height = field_height::REGULAR,
                      .marks = marks,
                      .corners = corner_flags::RIGHT,
                      .joinedLeft = joined,
                    };
                    (void) number_field("step", value, props, field);
                }
                (void) button("after", {.label = "After"}, after);
            });
            return kit_test::rasterise_last_frame(frame);
        };

        // Joined and disabled: the shared column is the live control's edge; the field's other sides are dimmed.
        const testing::soft_raster joinedOff = draw(true, true, field_mark_flags::NONE, item_state_flags::NONE);
        CHECK(shows(joinedOff.pixel(20, MIDDLE), edge));
        CHECK(shows(joinedOff.pixel(SHARED, MIDDLE), edge));
        CHECK(shows(joinedOff.pixel(138, MIDDLE), dimmed));
        CHECK(shows(joinedOff.pixel(110, 20), dimmed));
        CHECK(shows(joinedOff.pixel(110, 45), dimmed));
        // The clip ends with the field: the button drawn after it keeps its left edge.
        CHECK(shows(joinedOff.pixel(20, 73), edge));
        // Joined and enabled: still the control's edge there, whatever the field's own edge (a persisted one here).
        const testing::soft_raster joinedOn = draw(true, false, field_mark_flags::PERSISTED, item_state_flags::NONE);
        CHECK(shows(joinedOn.pixel(SHARED, MIDDLE), edge));
        CHECK(shows(joinedOn.pixel(138, MIDDLE), persist));
        // Its focus ring, outside the field, stays whole: its left side lies over the control, left of the column.
        const testing::soft_raster focused = draw(true, false, field_mark_flags::NONE, item_state_flags::FOCUSED);
        CHECK(shows(focused.pixel(SHARED - 1, MIDDLE), focus));
        CHECK(shows(focused.pixel(139, MIDDLE), focus));
        // Not joined (the default), a field draws its whole frame: its left edge covers the column it overlaps.
        const testing::soft_raster separate = draw(false, true, field_mark_flags::NONE, item_state_flags::NONE);
        CHECK(shows(separate.pixel(SHARED, MIDDLE), dimmed));
        CHECK(shows(separate.pixel(138, MIDDLE), dimmed));
    }

    TEST_CASE("vector_field - another component count asserts and draws nothing") {
        kit_test::kit_test_frame frame;
        std::array<f32, 1> one = {1.0f};
        std::array<f32, 5> five = {};
        (void) frame.frame([&] {
            {
                testing::expect_assert guard = {};
                const edit_result result = vector_field("one", one);
                CHECK(guard.count() == testing::expected_asserts(1));
                CHECK(result == edit_result{});
            }
            {
                testing::expect_assert guard = {};
                const edit_result result = vector_field("five", five);
                CHECK(guard.count() == testing::expected_asserts(1));
                CHECK(result == edit_result{});
            }
        });
        CHECK(frame.kit().record().count(widget_kind::VECTOR_FIELD) == 0);
    }

    TEST_CASE("colour_swatch - filled with the value, persisted ring, and a popup with its hex and its channels") {
        kit_test::kit_test_frame frame;
        frame.kit().set_canary_enabled(true);
        // Labels without text metrics have no size, and a popup of them none: the placeholder needs metrics.
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        theme_colour value = {0xff, 0xe2, 0xb8, 0xff};
        edit_log log = {};
        const rect bounds = rect::at(math::vec2(106.0f, 60.0f), math::vec2(198.0f, 22.0f));
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                const stock_canary_scope canary;
                log.add(colour_swatch("colour", value, {.marks = field_mark_flags::PERSISTED}, bounds));
            });
        };
        frame.set_mouse(math::vec2(500.0f, 500.0f), false);
        const ImGuiWindow *window = frame.frame([&] {
            log.add(colour_swatch("colour", value, {.marks = field_mark_flags::PERSISTED}, bounds));
        });
        const record_item &item = recorded(frame, "colour");
        CHECK(item.kind == widget_kind::COLOUR_SWATCH);
        CHECK(item.line == colour_token::PERSIST);
        const ImDrawList &drawList = kit_test::window_draw_list(window);
        CHECK(kit_test::near(kit_test::vertex_bounds(drawList, value), bounds));
        CHECK(kit_test::count_vertices(drawList, colour_of(frame, colour_token::PERSIST_SOFT)) > 0);

        kit_test::kit_probe_scope probe;
        frame.set_mouse(math::vec2(200.0f, 70.0f), false);
        draw();
        draw();
        frame.set_mouse(math::vec2(200.0f, 70.0f), true);
        draw();
        frame.set_mouse(math::vec2(200.0f, 70.0f), false);
        draw();
        // A new auto-sized window hides its first frame; the placeholder shows from the next.
        draw();

        // The popup shows the value as hex in a MONO field and its four channels with their tags; opening it edits
        // nothing.
        const record_item *hex = frame.kit().record().find("##hex");
        REQUIRE(hex != nullptr);
        CHECK(hex->kind == widget_kind::TEXT_FIELD);
        CHECK(hex->role == type_role::MONO);
        CHECK(frame.kit().record().text_of(*hex) == "#ffe2b8");
        const record_item *channels = frame.kit().record().find("channels");
        REQUIRE(channels != nullptr);
        CHECK(channels->kind == widget_kind::VECTOR_FIELD);
        CHECK(frame.kit().record().text_of(*channels).empty());
        CHECK(frame.kit().record().count(widget_kind::NUMBER_FIELD) == 4);
        CHECK(channels->bounds.width() == 63.0f * 4.0f + 3.0f * 4.0f);
        // The hex field after the before and now chips, to the picker's right edge.
        CHECK(hex->bounds.max.x == channels->bounds.max.x);
        CHECK(hex->bounds.width() == channels->bounds.width() - 28.0f * 2.0f - 6.0f);
        CHECK(log == edit_log{});
        CHECK(value == theme_colour{0xff, 0xe2, 0xb8, 0xff});
        CHECK(probe.stock_items() == 0);
        CHECK(frame.last_canary().vertices == 0);
        // The kit's popup chrome under the swatch, at least as wide: never ImGui's popup fill (head).
        const ImGuiContext &context = *ImGui::GetCurrentContext();
        REQUIRE(context.OpenPopupStack.Size == 1);
        const ImGuiWindow *popup = context.OpenPopupStack[0].Window;
        REQUIRE(popup != nullptr);
        CHECK(popup->Pos.y >= bounds.max.y);
        CHECK(popup->Size.x >= bounds.width());
        CHECK(kit_test::count_vertices(*popup->DrawList, colour_of(frame, colour_token::HEAD)) == 0);
        CHECK(context.OpenPopupStack[0].PopupId == ImHashStr("picker", 0, ImHashStr("colour", 0, window->ID)));
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("colour_swatch - every swatch opens a popup of its own, which a click outside closes") {
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        theme_colour first = {0x10, 0x20, 0x30, 0xff};
        theme_colour second = {0x40, 0x50, 0x60, 0xff};
        const rect firstBounds = rect::at(math::vec2(20.0f, 20.0f), math::vec2(100.0f, 22.0f));
        const rect secondBounds = rect::at(math::vec2(20.0f, 300.0f), math::vec2(100.0f, 22.0f));
        const auto draw = [&] {
            (void) frame.frame([&] {
                (void) colour_swatch("first", first, {}, firstBounds);
                (void) colour_swatch("second", second, {}, secondBounds);
            });
        };
        const auto click = [&](const math::vec2 &at) {
            frame.set_mouse(at, false);
            draw();
            frame.set_mouse(at, true);
            draw();
            frame.set_mouse(at, false);
            draw();
            draw();
        };
        draw();
        click(secondBounds.centre());
        const ImGuiContext &context = *ImGui::GetCurrentContext();
        REQUIRE(context.OpenPopupStack.Size == 1);
        // The second swatch's popup, with its value, under it.
        bool secondShown = false;
        bool firstShown = false;
        for (const record_item &item : frame.kit().record().items()) {
            secondShown = secondShown || frame.kit().record().text_of(item) == "#405060";
            firstShown = firstShown || frame.kit().record().text_of(item) == "#102030";
        }
        CHECK(secondShown);
        CHECK_FALSE(firstShown);
        REQUIRE(context.OpenPopupStack[0].Window != nullptr);
        CHECK(context.OpenPopupStack[0].Window->Pos.y >= secondBounds.max.y);
        // A click outside closes it.
        click(math::vec2(600.0f, 500.0f));
        CHECK(context.OpenPopupStack.Size == 0);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("asset_slot - #487 the picture picks, the name reveals, and only a writable value clears") {
        kit_test::kit_test_frame frame;
        const std::array<std::filesystem::path, 1> folders = {editor_test::bundled_font_folder()};
        CONJURE_REQUIRE_OK(frame.kit().type().try_rebuild(kit_test::builtin("Midnight"), 1.0f, folders));
        std::string value = "crate";
        const theme_colour colour = {0x40, 0xbe, 0x73, 0xff};
        asset_slot_actions actions = {.preview = true, .revealName = true};
        asset_slot_props props = {.thumbnail = colour, .display = "Crate", .width = 210.0f, .actions = &actions};
        const fixed_text_metrics metrics;
        const math::vec2 size = measure(props, metrics, make_token_set(kit_test::builtin("Midnight")));
        CHECK(size == math::vec2(210.0f, 44.0f));
        const rect area = rect::at(math::vec2(20.0f), size);
        edit_log log = {};
        bool disabled = false;
        const auto draw = [&] {
            actions.assigned = !value.empty();
            return frame.frame([&] {
                const disabled_scope off(disabled);
                log.add(asset_slot("picture", value, props, area));
            });
        };
        const auto click = [&](const math::vec2 &at) {
            frame.set_mouse(at, false);
            draw();
            frame.set_mouse(at, true);
            draw();
            frame.set_mouse(at, false);
            draw();
        };
        const rect picture = kit_test::vertex_bounds(kit_test::window_draw_list(draw()), colour);
        CHECK(kit_test::near(picture, rect::at(area.min, math::vec2(44.0f))));
        const rect name = recorded(frame, "##name").bounds;
        CHECK(name.height() == 22.0f);
        CHECK(name.centre().y == area.centre().y);
        const rect clear = recorded(frame, "slot_clear").bounds;
        click(picture.centre());
        CHECK(actions.pick);
        CHECK_FALSE(actions.reveal);
        click(math::vec2(name.min.x + 12.0f, name.centre().y));
        CHECK(actions.reveal);
        CHECK_FALSE(actions.pick);
        // The space after the name opens the picker too.
        click(name.centre());
        CHECK(actions.pick);
        CHECK_FALSE(actions.reveal);
        CHECK(log.committed == 0);
        props.marks = field_mark_flags::READ_ONLY;
        click(clear.centre());
        CHECK(frame.kit().record().find("slot_clear") == nullptr);
        props.marks = field_mark_flags::NONE;
        disabled = true;
        click(picture.centre());
        CHECK_FALSE(actions.pick);
        CHECK(frame.kit().record().find("slot_clear") == nullptr);
        CHECK(value == "crate");
        disabled = false;
        click(clear.centre());
        CHECK(log.committed == 1);
        CHECK(value.empty());
        draw();
        CHECK(frame.kit().record().find("slot_clear") == nullptr);
    }

    TEST_CASE("asset_slot - a 22 px thumbnail, then a text field that edits the name") {
        kit_test::kit_test_frame frame;
        std::string name = "cell_open";
        edit_log log = {};
        u32 nameId = 0;
        const theme_colour preview = {0xd6, 0xdb, 0xe3, 0xff};
        const rect bounds = rect::at(math::vec2(106.0f, 80.0f), math::vec2(198.0f, 22.0f));
        const ImGuiWindow *window = nullptr;
        const std::function<void()> draw = [&] {
            window = frame.frame([&] {
                {
                    const id_scope ids("texture");
                    nameId = field_id("name");
                }
                log.add(asset_slot("texture", name, {.thumbnail = preview}, bounds));
            });
        };
        draw();
        const rect thumbnail = kit_test::vertex_bounds(kit_test::window_draw_list(window), preview);
        CHECK(kit_test::near(thumbnail, rect::at(bounds.min, math::vec2(22.0f, 22.0f))));
        const record_item &slot = recorded(frame, "texture");
        CHECK(slot.kind == widget_kind::ASSET_SLOT);
        const record_item *field = frame.kit().record().find_id(nameId);
        REQUIRE(field != nullptr);
        CHECK(field->bounds == rect{math::vec2(134.0f, 80.0f), bounds.max});
        CHECK(frame.kit().record().text_of(*field) == "cell_open");
        enter_on(nameId);
        draw();
        draw();
        kit_test::type_text("cell_hidden");
        draw();
        tap(ImGuiKey_Enter, draw);
        CHECK(log.committed == 1);
        CHECK(name == "cell_hidden");
        // Without a preview the thumbnail is a sunken square.
        const ImGuiWindow *empty = frame.frame([&] {
            (void) asset_slot("texture", name, {}, bounds);
        });
        CHECK(kit_test::count_vertices(kit_test::window_draw_list(empty), preview) == 0);
    }

    TEST_CASE("asset_slot - #417 the icon says what the asset is, faint in an empty slot, none beside a thumbnail") {
        kit_test::kit_test_frame frame;
        const rect bounds = rect::at(math::vec2(106.0f, 80.0f), math::vec2(198.0f, 22.0f));
        const rect square = rect::at(bounds.min, math::vec2(22.0f, 22.0f));
        std::string value = "0f8fad5b-d9cb-469f-a165-70867728950e";
        // The vertices of a colour inside the square; the name field beside it has its own.
        const auto in_square = [&](const asset_slot_props &props, const rect &area, colour_token token, bool disabled) {
            const ImGuiWindow *window = frame.frame([&] {
                const disabled_scope off(disabled);
                (void) asset_slot("texture", value, props, area);
            });
            const theme_colour colour = frame.kit().tokens().colour(token);
            usize found = 0;
            for (const ImDrawVert &vertex : kit_test::window_draw_list(window).VtxBuffer) {
                const bool same = vertex.col == IM_COL32(colour.r, colour.g, colour.b, colour.a);
                found += same && square.contains(math::vec2(vertex.pos.x, vertex.pos.y)) ? 1u : 0u;
            }
            return found;
        };
        const asset_slot_props props = {.icon = "tile.sound", .display = "steps.wav"};
        CHECK(in_square(props, bounds, colour_token::STRONG, false) > 0);
        CHECK(in_square(props, bounds, colour_token::STRONG, true) == 0);
        CHECK(in_square(props, bounds, colour_token::DISABLED_TEXT, true) > 0);
        const asset_slot_props coloured = {.thumbnail = theme_colour{0xd6, 0xdb, 0xe3, 0xff}, .icon = "tile.sound"};
        CHECK(in_square(coloured, bounds, colour_token::STRONG, false) == 0);
        // A missing asset's is the problem icon in the warning colour, its name too, read only as well; a disabled
        // slot's is dimmed as any.
        asset_slot_props missing = {.icon = "tile.sound", .display = "steps.wav", .missing = true};
        CHECK(in_square(missing, bounds, colour_token::STRONG, false) == 0);
        CHECK(in_square(missing, bounds, colour_token::WARNING, false) > 0);
        CHECK(recorded(frame, "##name").text == colour_token::WARNING);
        missing.marks = field_mark_flags::READ_ONLY;
        CHECK(in_square(missing, bounds, colour_token::WARNING, false) > 0);
        CHECK(recorded(frame, "##name").text == colour_token::WARNING);
        CHECK(in_square(missing, bounds, colour_token::WARNING, true) == 0);
        CHECK(recorded(frame, "##name").text == colour_token::DISABLED_TEXT);
        // A slot too narrow for the icon shows none.
        const rect narrow = rect::at(bounds.min, math::vec2(10.0f, 22.0f));
        CHECK(in_square(props, narrow, colour_token::STRONG, false) == 0);
        value.clear();
        const asset_slot_props empty = {.icon = "tile.sound", .placeholder = "None"};
        CHECK(in_square(empty, bounds, colour_token::STRONG, false) == 0);
        CHECK(in_square(empty, bounds, colour_token::FAINT, false) > 0);
    }

    TEST_CASE("asset_slot - #417 a tile dropped anywhere on the slot is one edit, only where the caller takes it") {
        constexpr std::string_view OLD = "0f8fad5b-d9cb-469f-a165-70867728950e";
        constexpr std::string_view DRAGGED = "7c9e6679-7425-40de-944b-e07fc1f90ae7";
        kit_test::kit_test_frame frame;
        const rect bounds = rect::at(math::vec2(106.0f, 80.0f), math::vec2(198.0f, 22.0f));
        const math::vec2 onSquare(115.0f, 91.0f);
        const math::vec2 onField(250.0f, 91.0f);
        const math::vec2 beside(250.0f, 140.0f);
        std::string value = std::string(OLD);
        asset_slot_props props = {.icon = "tile.sound", .display = "steps.wav"};
        edit_log log = {};
        bool carrying = false;
        bool disabled = false;
        std::optional<rect> shown = std::nullopt;       // the part of the window that is drawn; nullopt: all of it
        const ImGuiWindow *window = nullptr;
        const std::function<void()> draw = [&] {
            window = frame.frame([&] {
                if (carrying) {
                    kit_test::carry_tile(DRAGGED);
                }
                if (shown.has_value()) {
                    const ImVec2 least(shown->min.x, shown->min.y);
                    ImGui::PushClipRect(least, ImVec2(shown->max.x, shown->max.y), true);
                }
                {
                    const disabled_scope off(disabled);
                    log.add(asset_slot("clip", value, props, bounds));
                }
                if (shown.has_value()) {
                    ImGui::PopClipRect();
                }
            });
        };
        const auto carry_to = [&](const math::vec2 &point) {
            frame.set_mouse(beside, true);
            carrying = true;
            draw();
            frame.set_mouse(point, true);
            draw();
            draw();
        };
        const auto let_go = [&](const math::vec2 &point) {
            carrying = false;
            frame.set_mouse(point, false);
            draw();
            draw();
            draw();
        };
        const auto edge_shows = [&] {
            const theme_colour line = frame.kit().tokens().colour(colour_token::DROP_LINE);
            return kit_test::count_vertices(kit_test::window_draw_list(window), line) > 0;
        };
        draw();
        const edit_log one = {.started = 1, .changed = 1, .committed = 1};

        SUBCASE("taken on the square and on the name, the edge around the slot while it is over it") {
            props.takesDrop = true;
            for (const math::vec2 &point : {onSquare, onField}) {
                CAPTURE(point.x);
                value = OLD;
                log = {};
                carry_to(beside);
                CHECK_FALSE(edge_shows());
                carry_to(point);
                CHECK(edge_shows());
                CHECK(value == OLD);
                CHECK(log == edit_log{});
                let_go(point);
                CHECK(value == DRAGGED);
                CHECK(log == one);
                CHECK_FALSE(edge_shows());
                CHECK(ImGui::GetCurrentContext()->ActiveId == 0);
            }
            // The asset it holds already: nothing to write.
            carry_to(onField);
            let_go(onField);
            CHECK(log == one);
            // Let go beside it: nothing lands.
            value = OLD;
            carry_to(onField);
            carry_to(beside);
            let_go(beside);
            CHECK(value == OLD);
        }
        SUBCASE("refused: no edge, the reason for the dragged name, nothing written") {
            props.refusal = "Clip takes a sound file";
            carry_to(onField);
            CHECK_FALSE(edge_shows());
            CHECK(frame.kit().drag_refusal() == "Clip takes a sound file");
            carry_to(beside);
            CHECK(frame.kit().drag_refusal().empty());
            carry_to(onField);
            let_go(onField);
            CHECK(value == OLD);
            CHECK(log == edit_log{});
            // ImGui keeps the drag for a frame after the button is let go, and the reason lasts one longer.
            draw();
            REQUIRE(ImGui::GetDragDropPayload() == nullptr);
            CHECK(frame.kit().drag_refusal().empty());
        }
        SUBCASE("read only or disabled: neither taken nor refused") {
            props.refusal = "Clip takes a sound file";
            for (const bool off : {true, false}) {
                CAPTURE(off);
                disabled = off;
                props.marks = off ? field_mark_flags::NONE : field_mark_flags::READ_ONLY;
                props.takesDrop = false;
                carry_to(onField);
                CHECK(frame.kit().drag_refusal().empty());
                props.takesDrop = true;
                draw();
                CHECK_FALSE(edge_shows());
                let_go(onField);
                CHECK(value == OLD);
                CHECK(log == edit_log{});
            }
        }
        SUBCASE("scrolled partly out of view: only its visible part takes it") {
            props.takesDrop = true;
            shown = rect{math::vec2(0.0f, 0.0f), math::vec2(400.0f, 88.0f)};
            carry_to(onField);
            let_go(onField);
            CHECK(value == OLD);
            const math::vec2 visible(onField.x, 84.0f);
            carry_to(visible);
            let_go(visible);
            CHECK(value == DRAGGED);
        }
    }

    TEST_CASE("asset_slot - the display at rest, the value itself edited, the value shown without a display") {
        // editor UX round 2, item 13: an asset reference shows the asset's name and edits its guid, as a reference
        // field shows its display and edits its value.
        kit_test::kit_test_frame frame;
        std::string guid = "0f8fad5b-d9cb-469f-a165-70867728950e";
        std::string_view display = "crate.png";
        u32 nameId = 0;
        const rect bounds = rect::at(math::vec2(106.0f, 80.0f), math::vec2(198.0f, 22.0f));
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                {
                    const id_scope ids("texture");
                    nameId = field_id("name");
                }
                (void) asset_slot("texture", guid, {.display = display, .placeholder = "None"}, bounds);
            });
        };
        const auto shown = [&]() {
            const record_item *field = frame.kit().record().find_id(nameId);
            REQUIRE(field != nullptr);
            return std::string(frame.kit().record().text_of(*field));
        };
        draw();
        CHECK(shown() == "crate.png");
        // An edit starts from the value, the guid, never the name shown; Escape ends it, the name shown again.
        enter_on(nameId);
        draw();
        draw();
        CHECK(frame.kit().edits().buffer() == guid);
        tap(ImGuiKey_Escape, draw);
        draw();
        CHECK(shown() == "crate.png");
        CHECK(guid == "0f8fad5b-d9cb-469f-a165-70867728950e");
        // A started edit commits what is typed over the guid.
        enter_on(nameId);
        draw();
        draw();
        tap(ImGuiKey_Backspace, draw);
        kit_test::type_text("abc");
        draw();
        tap(ImGuiKey_Enter, draw);
        CHECK(guid == "abc");
        // Without a display the value shows; without either the placeholder.
        display = {};
        draw();
        CHECK(shown() == "abc");
        guid.clear();
        draw();
        bool placeholder = false;
        for (const record_item &item : frame.kit().record().items()) {
            placeholder = placeholder || frame.kit().record().text_of(item) == "None";
        }
        CHECK(placeholder);
    }

    TEST_CASE("colour_swatch and asset_slot - disabled, the value dims towards panel in every theme, recognisable") {
        // The rest of a disabled column dims (3.16.4), so the swatches do too (3.16.12): the value moved
        // DISABLED_SWATCH_MIX towards panel, inside the disabled edge, still telling one colour from another.
        // A saturated red, the gallery's light peach and the asset slot sample's grey.
        constexpr std::array<theme_colour, 3> VALUES = {{
            {0xe0, 0x4a, 0x3c, 0xff}, {0xff, 0xe2, 0xb8, 0xff}, {0xd6, 0xdb, 0xe3, 0xff},
        }};
        const rect swatchBounds = rect::at(math::vec2(20.0f, 20.0f), math::vec2(80.0f, 22.0f));
        const rect slotBounds = rect::at(math::vec2(20.0f, 60.0f), math::vec2(200.0f, 22.0f));
        const rect thumbnailBounds = rect::at(slotBounds.min, math::vec2(22.0f, 22.0f));
        kit_test::kit_test_frame frame;
        std::string asset = "cell_open";
        for (const std::string_view name : kit_test::builtin_theme_names()) {
            frame.kit().apply_theme(kit_test::builtin(name));
            const theme_colour panel = colour_of(frame, colour_token::PANEL);
            for (const theme_colour &sample : VALUES) {
                CAPTURE(name);
                CAPTURE(to_string(sample));
                theme_colour value = sample;
                const theme_colour dimmed = mix_theme_colours(value, panel, DISABLED_SWATCH_MIX);
                const auto swatch = [&](bool disabled) -> const ImDrawList & {
                    return kit_test::window_draw_list(frame.frame([&] {
                        const disabled_scope off(disabled);
                        (void) colour_swatch("colour", value, {}, swatchBounds);
                    }));
                };
                const auto slot = [&](bool disabled) -> const ImDrawList & {
                    return kit_test::window_draw_list(frame.frame([&] {
                        const disabled_scope off(disabled);
                        (void) asset_slot("texture", asset, {.thumbnail = value}, slotBounds);
                    }));
                };
                // Enabled: the value itself.
                CHECK(kit_test::near(kit_test::vertex_bounds(swatch(false), value), swatchBounds));
                CHECK(kit_test::count_vertices(swatch(false), dimmed) == 0);
                CHECK(kit_test::near(kit_test::vertex_bounds(slot(false), value), thumbnailBounds));

                // Disabled: the dimmed value fills the same rectangles, the value itself is gone, the edge is dimmed.
                const ImDrawList &disabledSwatch = swatch(true);
                CHECK(kit_test::count_vertices(disabledSwatch, value) == 0);
                CHECK(kit_test::near(kit_test::vertex_bounds(disabledSwatch, dimmed), swatchBounds));
                CHECK(recorded(frame, "colour").line == colour_token::DISABLED_LINE);
                CHECK(kit_test::count_vertices(disabledSwatch, colour_of(frame, colour_token::DISABLED_LINE)) > 0);
                const ImDrawList &disabledSlot = slot(true);
                CHECK(kit_test::count_vertices(disabledSlot, value) == 0);
                CHECK(kit_test::near(kit_test::vertex_bounds(disabledSlot, dimmed), thumbnailBounds));
                CHECK(recorded(frame, "texture").line == colour_token::DISABLED_LINE);

                // Visibly dimmer than the value, towards the panel, and still apart from the panel it sits on.
                CHECK(theme_colour_difference(dimmed, value) >= MIN_STATE_STEP);
                CHECK(theme_colour_difference(dimmed, panel) >= MIN_STATE_STEP);
                CHECK(theme_colour_difference(dimmed, panel) < theme_colour_difference(value, panel));
                CHECK(value == sample);
            }
        }
    }

    TEST_CASE("colour_swatch and asset_slot - disabled, only the colour dims: a transparent value stays undrawn") {
        // The dimming mixed the alpha towards the opaque panel too: a transparent value, drawn as nothing while
        // enabled, became a half-opaque square of its hidden colour, and a translucent one denser.
        constexpr std::array<theme_colour, 3> VALUES = {{
            {0x00, 0x00, 0x00, 0x00}, {0xff, 0xff, 0xff, 0x00}, {0xe0, 0x4a, 0x3c, 0x80},
        }};
        const rect swatchBounds = rect::at(math::vec2(20.0f, 20.0f), math::vec2(80.0f, 22.0f));
        const rect slotBounds = rect::at(math::vec2(20.0f, 60.0f), math::vec2(200.0f, 22.0f));
        const rect thumbnailBounds = rect::at(slotBounds.min, math::vec2(22.0f, 22.0f));
        kit_test::kit_test_frame frame;
        frame.kit().apply_theme(kit_test::builtin("Midnight"));
        const theme_colour panel = colour_of(frame, colour_token::PANEL);
        REQUIRE(panel.a == 0xff);
        std::string asset = "cell_open";
        for (const theme_colour &sample : VALUES) {
            CAPTURE(to_string(sample));
            theme_colour value = sample;
            // What the dimming must draw, and what mixing the alpha too drew.
            theme_colour dimmed = mix_theme_colours(value, panel, DISABLED_SWATCH_MIX);
            const theme_colour denser = dimmed;
            dimmed.a = value.a;
            REQUIRE(denser.a != value.a);
            const auto draw = [&](bool disabled) -> const ImDrawList & {
                return kit_test::window_draw_list(frame.frame([&] {
                    const disabled_scope off(disabled);
                    (void) colour_swatch("colour", value, {}, swatchBounds);
                    (void) asset_slot("texture", asset, {.thumbnail = value}, slotBounds);
                }));
            };
            const usize enabledVertices = static_cast<usize>(draw(false).VtxBuffer.Size);
            const ImDrawList &disabled = draw(true);
            CHECK(kit_test::count_vertices(disabled, denser) == 0);
            if (value.a == 0) {
                // Nothing fills either square, as while enabled: the disabled edges take the same vertices.
                CHECK(static_cast<usize>(disabled.VtxBuffer.Size) == enabledVertices);
                CHECK(kit_test::count_vertices(disabled, dimmed) == 0);
            } else {
                // The translucent value keeps its alpha over its dimmed colour, in both squares.
                const rect squares{swatchBounds.min, math::vec2(swatchBounds.max.x, thumbnailBounds.max.y)};
                CHECK(kit_test::near(kit_test::vertex_bounds(disabled, dimmed), squares));
            }
            CHECK(value == sample);
        }
    }

    TEST_CASE("fields - zero canary vertices and zero stock items, idle and while editing [kit_conformance]") {
        kit_test::kit_test_frame frame;
        frame.kit().set_canary_enabled(true);
        std::string text = "Cell (19)";
        std::string search = {};
        f32 number = 0.9f;
        std::array<f32, 2> size = {0.9f, 0.9f};
        theme_colour colour = {0xff, 0xe2, 0xb8, 0xff};
        u32 textId = 0;
        u32 numberId = 0;
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                const stock_canary_scope canary;
                textId = field_id("text");
                numberId = field_id("number");
                (void) text_field("text", text, {.marks = field_mark_flags::PERSISTED});
                (void) search_field("search", search, {.placeholder = "Search entities"});
                (void) number_field("number", number);
                (void) number_field("track", number, {.minimum = 0.0, .maximum = 1.0, .track = true});
                (void) vector_field("size", size);
                (void) colour_swatch("colour", colour);
                (void) asset_slot("asset", text);
                const disabled_scope disabled(true);
                (void) number_field("disabled", number);
            });
        };
        draw();
        kit_test::kit_probe_scope probe;
        draw();
        CHECK(probe.stock_items() == 0);
        CHECK(frame.last_canary().vertices == 0);
        enter_on(textId);
        draw();
        draw();
        CHECK(frame.kit().edits().owns(textId));
        probe.reset();
        draw();
        CHECK(probe.stock_items() == 0);
        CHECK(kit_test::canary_vertices() == 0);
        tap(ImGuiKey_Escape, draw);
        enter_on(numberId);
        draw();
        draw();
        CHECK(frame.kit().edits().owns(numberId));
        probe.reset();
        draw();
        CHECK(probe.stock_items() == 0);
        CHECK(kit_test::canary_vertices() == 0);
        tap(ImGuiKey_Escape, draw);
        CHECK(number == 0.9f);
    }

    TEST_CASE("fields - steady frames allocate nothing") {
        kit_test::kit_test_frame frame;
        std::string text = "Cell (19)";
        f64 number = -1.25;
        std::array<f32, 3> position = {-1.25f, -0.5f, 0.0f};
        const std::array<std::function<void()>, 4> bodies = {
            [&] {
                (void) text_field("text", text);
            },
            [&] {
                (void) number_field("number", number);
            },
            [&] {
                (void) number_field("track", number, {.minimum = -2.0, .maximum = 2.0, .track = true});
            },
            [&] {
                (void) vector_field("position", position);
            },
        };
        for (usize index = 0; index < bodies.size(); ++index) {
            CAPTURE(index);
            for (i32 warm = 0; warm < 3; ++warm) {
                (void) frame.frame(bodies[index]);
            }
            CONJURE_CHECK_NO_ALLOCATIONS((void) frame.frame(bodies[index]));
        }
    }

    TEST_CASE("regression - controls-fields-1 a click anywhere on a text field starts an edit ImGui takes") {
        kit_test::kit_test_frame frame;
        std::string value = "abc";
        edit_log log = {};
        u32 id = 0;
        const rect bounds = rect::at(math::vec2(20.0f, 20.0f), math::vec2(200.0f, 22.0f));
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                id = field_id("name");
                log.add(text_field("name", value, {}, bounds));
            });
        };
        // The text area runs from 26 to 214 (PAD_FIELD 6). Wherever the press lands, ImGui holds the edit, and the
        // caret goes to the nearer end of the text.
        math::vec2 point(0.0f, 0.0f);
        std::string expected = {};
        SUBCASE("the left padding") {
            point = math::vec2(23.0f, 30.0f);
            expected = "Xabc";
        }
        SUBCASE("the right padding") {
            point = math::vec2(217.0f, 30.0f);
            expected = "abcX";
        }
        SUBCASE("the first pixel column") {
            point = math::vec2(20.0f, 21.0f);
            expected = "Xabc";
        }
        SUBCASE("the last pixel column") {
            point = math::vec2(219.5f, 41.5f);
            expected = "abcX";
        }
        press(frame, point, draw);
        CHECK(log.started == 1);
        CHECK(frame.kit().edits().owns(id));
        CHECK(active_id() == id);
        CHECK(ImGui::TempInputIsActive(id));
        release(frame, point, draw);
        kit_test::type_text("X");
        draw();
        tap(ImGuiKey_Enter, draw);
        CHECK(log == edit_log{1, log.changed, 1, 0});
        CHECK(value == expected);
    }

    TEST_CASE("regression - controls-fields-1 a click on the padding of a field being edited moves the caret") {
        kit_test::kit_test_frame frame;
        std::string value = "abc";
        edit_log log = {};
        u32 id = 0;
        const rect bounds = rect::at(math::vec2(20.0f, 20.0f), math::vec2(200.0f, 22.0f));
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                id = field_id("name");
                log.add(text_field("name", value, {}, bounds));
            });
        };
        // Right of the text: the caret at its end.
        press(frame, math::vec2(150.0f, 30.0f), draw);
        release(frame, math::vec2(150.0f, 30.0f), draw);
        kit_test::type_text("1");
        draw();
        // The left padding is the field's: the edit goes on, the caret before the text.
        press(frame, math::vec2(23.0f, 30.0f), draw);
        release(frame, math::vec2(23.0f, 30.0f), draw);
        CHECK(frame.kit().edits().owns(id));
        CHECK(log.committed == 0);
        CHECK(log.cancelled == 0);
        kit_test::type_text("2");
        draw();
        tap(ImGuiKey_Enter, draw);
        CHECK(log == edit_log{1, log.changed, 1, 0});
        CHECK(value == "2abc1");
    }

    TEST_CASE("regression - controls-fields-1 a click on a search field's icon starts an edit, the caret first") {
        kit_test::kit_test_frame frame;
        std::string value = "cell";
        edit_log log = {};
        u32 id = 0;
        // The icon spans 16 to 28 (PAD_SEARCH 8, 12 px), the text starts at 34 (GAP_ROW 6).
        const rect bounds = rect::at(math::vec2(8.0f, 8.0f), math::vec2(246.0f, 26.0f));
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                id = field_id("search");
                log.add(search_field("search", value, {.placeholder = "Search entities"}, bounds));
            });
        };
        press(frame, math::vec2(22.0f, 21.0f), draw);
        CHECK(log.started == 1);
        CHECK(active_id() == id);
        release(frame, math::vec2(22.0f, 21.0f), draw);
        kit_test::type_text("X");
        draw();
        tap(ImGuiKey_Enter, draw);
        CHECK(log == edit_log{1, log.changed, 1, 0});
        CHECK(value == "Xcell");
    }

    TEST_CASE("regression - controls-fields-1 Ctrl+click and a read-only click on a number field's padding edit it") {
        kit_test::kit_test_frame frame;
        f64 value = 2.5;
        edit_log log = {};
        u32 id = 0;
        number_field_props props = {};
        bool control = false;
        math::vec2 point(0.0f, 0.0f);
        // The text area runs from 26 to 114 (PAD_FIELD 6).
        SUBCASE("Ctrl+click on the left padding") {
            control = true;
            point = math::vec2(22.0f, 111.0f);
        }
        SUBCASE("Ctrl+click on the right padding") {
            control = true;
            point = math::vec2(117.0f, 111.0f);
        }
        SUBCASE("a click on a read-only field's padding") {
            props.marks = field_mark_flags::READ_ONLY;
            point = math::vec2(22.0f, 111.0f);
        }
        const rect bounds = rect::at(math::vec2(20.0f, 100.0f), math::vec2(100.0f, 22.0f));
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                id = field_id("value");
                log.add(number_field("value", value, props, bounds));
            });
        };
        frame.set_mouse(point, false);
        draw();
        draw();
        kit_test::key(ImGuiMod_Ctrl, control);
        frame.set_mouse(point, true);
        draw();
        CHECK(log.started == 1);
        CHECK(frame.kit().edits().owns(id));
        CHECK(active_id() == id);
        CHECK(ImGui::TempInputIsActive(id));
        kit_test::key(ImGuiMod_Ctrl, false);
        release(frame, point, draw);
        tap(ImGuiKey_Escape, draw);
        CHECK(log == edit_log{1, 0, 0, 1});
        CHECK(value == 2.5);
    }

    TEST_CASE("regression - controls-fields-2 a displaced field compares with the text its edit started from") {
        kit_test::kit_test_frame frame;
        testing::log_capture logs;
        std::string first = "one";
        std::string notes = {};
        std::string external = {};
        SUBCASE("a text longer than the buffer, displaced without typing") {
            // Two bytes a character, so the buffer's 1023 bytes would end inside one.
            for (usize index = 0; index < 750; ++index) {
                notes += "\xc3\xa9";
            }
        }
        SUBCASE("a value changed elsewhere (undo, the AI protocol) while its field was edited") {
            notes = "short";
            external = "changed by undo";
        }
        const std::string original = notes;
        edit_log firstLog = {};
        edit_log notesLog = {};
        const rect firstBounds = rect::at(math::vec2(20.0f, 20.0f), math::vec2(180.0f, 22.0f));
        const rect notesBounds = rect::at(math::vec2(20.0f, 60.0f), math::vec2(180.0f, 22.0f));
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                firstLog.add(text_field("first", first, {}, firstBounds));
                notesLog.add(text_field("notes", notes, {}, notesBounds));
            });
        };
        // An edit of the notes in which nothing is typed.
        press(frame, math::vec2(190.0f, 70.0f), draw);
        release(frame, math::vec2(190.0f, 70.0f), draw);
        CHECK(notesLog.started == 1);
        if (!external.empty()) {
            notes = external;
        }
        // The first field, drawn earlier, takes the session; the notes collect their edit in the same frame.
        press(frame, math::vec2(190.0f, 30.0f), draw);
        CHECK(firstLog.started == 1);
        CHECK(notesLog.committed == 0);
        CHECK(notesLog.cancelled == 1);
        CHECK(notes == (external.empty() ? original : external));
        CHECK(frame.kit().edits().pending_owner() == 0);
    }

    TEST_CASE("regression - controls-fields-2 a too long text is cut between characters, never committed") {
        kit_test::kit_test_frame frame;
        testing::log_capture logs;
        // An e acute across bytes 1022 and 1023: a cut after the buffer's 1023 bytes would split it.
        const std::string original = std::string(1022, 'x') + "\xc3\xa9" + std::string(100, 'y');
        std::string notes = original;
        edit_log log = {};
        u32 id = 0;
        const rect bounds = rect::at(math::vec2(20.0f, 20.0f), math::vec2(300.0f, 22.0f));
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                id = field_id("notes");
                log.add(text_field("notes", notes, {}, bounds));
            });
        };
        draw();
        enter_on(id);
        draw();
        draw();
        CHECK(log.started == 1);
        const std::string_view edited = frame.kit().edits().buffer();
        CHECK(edited.size() == 1022);
        CHECK(original.starts_with(edited));
        CHECK(logs.contains(core::log_level::WARN, "edit buffer"));
        // Edited read-only: typing changes nothing, and Enter commits nothing.
        kit_test::type_text("zz");
        draw();
        tap(ImGuiKey_Enter, draw);
        CHECK(log.committed == 0);
        CHECK(log.cancelled == 1);
        CHECK(notes == original);
    }

    TEST_CASE("regression - controls-fields-3 the swatch's popup lays its fields out in its own window") {
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        theme_colour value = {0xff, 0xe2, 0xb8, 0xff};
        f32 stripEnd = 0.0f;
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                toolbar_strip row("row", strip_size::TOOL);
                (void) colour_swatch("colour", value, {.width = 40.0f});
                (void) button("after", {.label = "After"});
                stripEnd = row.next_start();
            });
        };
        frame.set_mouse(math::vec2(500.0f, 500.0f), false);
        draw();
        const f32 closedEnd = stripEnd;
        const rect swatch = recorded(frame, "colour").bounds;
        press(frame, swatch.centre(), draw);
        release(frame, swatch.centre(), draw);
        // A new auto-sized window hides its first frame; the popup shows from the next.
        draw();

        // The strip places only its own widgets.
        CHECK(stripEnd == closedEnd);
        CHECK(recorded(frame, "after").bounds.min.x > swatch.max.x);
        // The hex field and the channels go one under the other in the popup window.
        const ImGuiContext &context = *ImGui::GetCurrentContext();
        REQUIRE(context.OpenPopupStack.Size == 1);
        const ImGuiWindow *popup = context.OpenPopupStack[0].Window;
        REQUIRE(popup != nullptr);
        const record_item *hex = frame.kit().record().find("##hex");
        const record_item *channels = frame.kit().record().find("channels");
        REQUIRE(hex != nullptr);
        REQUIRE(channels != nullptr);
        const ImRect area = popup->Rect();
        for (const record_item *part : {hex, channels}) {
            CHECK(part->bounds.min.x >= area.Min.x);
            CHECK(part->bounds.min.y >= area.Min.y);
            CHECK(part->bounds.max.x <= area.Max.x + 1.0f);
            CHECK(part->bounds.max.y <= area.Max.y + 1.0f);
        }
        CHECK(channels->bounds.min.y >= hex->bounds.max.y);
        CHECK(hex->bounds.min.x > channels->bounds.min.x);
        CHECK(hex->bounds.max.x == channels->bounds.max.x);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("regression - controls-fields-4 integer fields reach every value of their type, exactly") {
        kit_test::kit_test_frame frame;
        i32 small = 0;
        i64 large = 0;
        edit_log smallLog = {};
        edit_log largeLog = {};
        u32 smallId = 0;
        u32 largeId = 0;
        const rect smallBounds = rect::at(math::vec2(20.0f, 100.0f), math::vec2(200.0f, 22.0f));
        const rect largeBounds = rect::at(math::vec2(20.0f, 140.0f), math::vec2(300.0f, 22.0f));
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                smallId = field_id("small");
                largeId = field_id("large");
                smallLog.add(number_field("small", small, {}, smallBounds));
                largeLog.add(number_field("large", large, {}, largeBounds));
            });
        };
        draw();
        enter_text(smallId, "2147483647", draw);
        CHECK(small == std::numeric_limits<i32>::max());
        enter_text(smallId, "-2147483648", draw);
        CHECK(small == std::numeric_limits<i32>::min());
        // One past the type's range is refused, never wrapped or saturated.
        enter_text(smallId, "2147483648", draw);
        CHECK(small == std::numeric_limits<i32>::min());
        CHECK(smallLog == edit_log{3, smallLog.changed, 2, 1});

        // Above 2^53, where a double holds only every other integer.
        enter_text(largeId, "9007199254740993", draw);
        CHECK(large == 9007199254740993);
        enter_text(largeId, "9223372036854775807", draw);
        CHECK(large == std::numeric_limits<i64>::max());
        enter_text(largeId, "-9223372036854775808", draw);
        CHECK(large == std::numeric_limits<i64>::min());
        enter_text(largeId, "9223372036854775808", draw);
        CHECK(large == std::numeric_limits<i64>::min());
        // Written with a point it goes through a double, which cannot say which integer it was: refused.
        enter_text(largeId, "9007199254740993.0", draw);
        CHECK(large == std::numeric_limits<i64>::min());
        CHECK(largeLog == edit_log{5, largeLog.changed, 3, 2});
    }

    TEST_CASE("regression - controls-fields-4 Escape after a drag puts an integer's exact start value back") {
        CHECK(drag_then_escape<i32>(std::numeric_limits<i32>::max(), -40.0f) == std::numeric_limits<i32>::max());
        CHECK(drag_then_escape<i32>(std::numeric_limits<i32>::min(), 40.0f) == std::numeric_limits<i32>::min());
        CHECK(drag_then_escape<i64>(9007199254740993, 40.0f) == 9007199254740993);
        constexpr i64 NEAR_MAX = std::numeric_limits<i64>::max() - 3;
        CHECK(drag_then_escape<i64>(NEAR_MAX, -40.0f) == NEAR_MAX);
    }

    TEST_CASE("regression - controls-fields-4 an integer field's limits are the whole numbers within them") {
        kit_test::kit_test_frame frame;
        i32 value = 5;
        edit_log log = {};
        u32 id = 0;
        const number_field_props props = {.speed = 1.0, .minimum = 0.5, .maximum = 9.5};
        const rect bounds = rect::at(math::vec2(20.0f, 100.0f), math::vec2(100.0f, 22.0f));
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                id = field_id("count");
                log.add(number_field("count", value, props, bounds));
            });
        };
        draw();
        enter_text(id, "10", draw);
        CHECK(value == 9);
        enter_text(id, "0", draw);
        CHECK(value == 1);
        // A drag far to the right stops at the same 9.
        wait(draw);
        press(frame, math::vec2(60.0f, 111.0f), draw);
        frame.set_mouse(math::vec2(400.0f, 111.0f), true);
        draw();
        CHECK(value == 9);
        release(frame, math::vec2(400.0f, 111.0f), draw);
        CHECK(log.committed == 3);
    }

    TEST_CASE("regression - controls-fields-6 a field narrower than its padding shows no text and starts no edit") {
        kit_test::kit_test_frame frame;
        std::string text = "World";
        f64 number = 1.25;
        edit_log textLog = {};
        edit_log numberLog = {};
        u32 textId = 0;
        u32 numberId = 0;
        const ImGuiWindow *window = nullptr;
        // 10 and 11 px: less than the two 6 px paddings.
        const rect textBounds = rect::at(math::vec2(20.0f, 20.0f), math::vec2(10.0f, 22.0f));
        const rect numberBounds = rect::at(math::vec2(20.0f, 60.0f), math::vec2(11.0f, 22.0f));
        const std::function<void()> draw = [&] {
            window = frame.frame([&] {
                textId = field_id("text");
                numberId = field_id("number");
                textLog.add(text_field("text", text, {}, textBounds));
                numberLog.add(number_field("number", number, {.speed = 1.0}, numberBounds));
            });
        };
        draw();
        const theme_colour strong = colour_of(frame, colour_token::STRONG);
        CHECK(kit_test::count_vertices(kit_test::window_draw_list(window), strong) == 0);
        enter_on(textId);
        draw();
        draw();
        enter_on(numberId);
        draw();
        draw();
        CHECK(textLog == edit_log{});
        CHECK(numberLog == edit_log{});
        CHECK(frame.kit().edits().owner() == 0);
        CHECK(active_id() == 0);
        // A press still drags the number.
        press(frame, math::vec2(25.0f, 71.0f), draw);
        frame.set_mouse(math::vec2(65.0f, 71.0f), true);
        draw();
        CHECK(number > 1.25);
        release(frame, math::vec2(65.0f, 71.0f), draw);
        CHECK(numberLog == edit_log{1, numberLog.changed, 1, 0});
    }

    TEST_CASE("regression - controls-fields-6 an edit whose field loses its width ends there") {
        kit_test::kit_test_frame frame;
        std::string value = "World";
        edit_log log = {};
        u32 id = 0;
        f32 width = 200.0f;
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                id = field_id("name");
                const rect bounds = rect::at(math::vec2(20.0f, 20.0f), math::vec2(width, 22.0f));
                log.add(text_field("name", value, {}, bounds));
            });
        };
        draw();
        enter_on(id);
        draw();
        draw();
        kit_test::type_text("x");
        draw();
        CHECK(frame.kit().edits().owns(id));
        // A click elsewhere would have committed it: so does the field losing its room.
        SUBCASE("no width at all") {
            width = 0.0f;
        }
        SUBCASE("narrower than its padding") {
            width = 10.0f;
        }
        draw();
        CHECK(log == edit_log{1, log.changed, 1, 0});
        CHECK(value == "x");
        CHECK_FALSE(frame.kit().edits().owns(id));
        CHECK(active_id() != id);
        draw();
        CHECK(active_id() != id);
    }

    TEST_CASE("regression - controls-fields-6 an asset slot narrower than its thumbnail keeps both parts inside it") {
        kit_test::kit_test_frame frame;
        std::string name = "cell_open";
        u32 nameId = 0;
        const rect bounds = rect::at(math::vec2(106.0f, 80.0f), math::vec2(20.0f, 22.0f));
        (void) frame.frame([&] {
            {
                const id_scope ids("texture");
                nameId = field_id("name");
            }
            (void) asset_slot("texture", name, {}, bounds);
        });
        const record_item *field = frame.kit().record().find_id(nameId);
        REQUIRE(field != nullptr);
        CHECK(field->bounds.min.x <= field->bounds.max.x);
        CHECK(field->bounds.min.x >= bounds.min.x);
        CHECK(field->bounds.max.x <= bounds.max.x);
    }

    TEST_CASE("number_field - extra drag precision is opt-in and preserves the text edit") {
        kit_test::kit_test_frame frame;
        f64 value = 0.123456789;
        u32 id = 0;
        number_field_props props = {};
        props.speed = 0.0001;
        const rect bounds = rect::at(math::vec2(20.0f, 100.0f), math::vec2(140.0f, 22.0f));
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                id = field_id("value");
                (void) number_field("value", value, props, bounds);
            });
        };
        draw();
        SUBCASE("the default drag still rounds to three places") {
            value = 0.125;
            props.speed = 0.0014;
            ImGui::ActivateItemByID(id);
            draw();
            tap(ImGuiKey_RightArrow, draw);
            CHECK(value == doctest::Approx(0.126).epsilon(1.0e-8));
        }
        SUBCASE("a finer step leaves the editable digits alone") {
            props.dragDecimals = 4;
            enter_on(id);
            draw();
            draw();
            CHECK(frame.kit().edits().owns(id));
            tap(ImGuiKey_Enter, draw);
            CHECK(value == 0.123456789);
            value = 0.125;
            ImGui::ActivateItemByID(id);
            draw();
            tap(ImGuiKey_RightArrow, draw);
            CHECK(value == doctest::Approx(0.1251).epsilon(1.0e-8));
        }
    }

    TEST_CASE("regression - controls-fields-7 Enter during a keyboard tweak continues it: one start, one end") {
        kit_test::kit_test_frame frame;
        f64 value = 1.0;
        edit_log log = {};
        u32 id = 0;
        const rect bounds = rect::at(math::vec2(20.0f, 100.0f), math::vec2(100.0f, 22.0f));
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                id = field_id("value");
                log.add(number_field("value", value, {.speed = 0.5}, bounds));
            });
        };
        draw();
        // Space: a keyboard tweak (an activation without PreferInput), then the right arrow steps the value.
        ImGui::ActivateItemByID(id);
        draw();
        CHECK(active_id() == id);
        tap(ImGuiKey_RightArrow, draw);
        CHECK(value == 1.5);
        CHECK(log == edit_log{1, 1, 0, 0});
        // Enter: the text edit goes on with the tweak, without a second start.
        enter_on(id);
        draw();
        draw();
        CHECK(frame.kit().edits().owns(id));
        CHECK(log.started == 1);
        f64 expected = 0.0;
        bool committed = false;
        SUBCASE("Escape puts the tweak's start value back") {
            tap(ImGuiKey_Escape, draw);
            expected = 1.0;
        }
        SUBCASE("a new text commits it") {
            kit_test::type_text("7");
            draw();
            tap(ImGuiKey_Enter, draw);
            expected = 7.0;
            committed = true;
        }
        SUBCASE("Enter keeps the tweaked value and commits it") {
            tap(ImGuiKey_Enter, draw);
            expected = 1.5;
            committed = true;
        }
        // Nothing more is reported afterwards: one start, one end.
        draw();
        draw();
        CHECK(value == expected);
        CHECK(log.started == 1);
        CHECK(log.committed == (committed ? 1u : 0u));
        CHECK(log.cancelled == (committed ? 0u : 1u));
        CHECK_FALSE(frame.kit().edits().dragging(id));
    }

    TEST_CASE("regression - controls-fields-8 the frames of an edit in progress allocate nothing") {
        kit_test::kit_test_frame frame;
        // 19 characters: beyond the small-string buffer of every standard library.
        f64 number = 0.1 + 0.2;
        std::string text = "Cell (19)";
        u32 numberId = 0;
        u32 textId = 0;
        // The ids once: field_id formats the hidden label, which allocates.
        const std::function<void()> body = [&] {
            if (numberId == 0) {
                numberId = field_id("number");
                textId = field_id("text");
            }
            (void) number_field("number", number);
            (void) text_field("text", text);
        };
        const std::function<void()> draw = [&] {
            (void) frame.frame(body);
        };
        draw();
        u32 edited = 0;
        SUBCASE("a number field") {
            enter_on(numberId);
            edited = numberId;
        }
        SUBCASE("a text field") {
            enter_on(textId);
            edited = textId;
        }
        for (i32 warm = 0; warm < 4; ++warm) {
            draw();
        }
        REQUIRE(frame.kit().edits().owns(edited));
        CONJURE_CHECK_NO_ALLOCATIONS(draw());
        CHECK(frame.kit().edits().owns(edited));
    }

    TEST_CASE("regression - controls-fields-9 a drag of a NaN changes nothing and reports nothing") {
        kit_test::kit_test_frame frame;
        f64 value = std::numeric_limits<f64>::quiet_NaN();
        edit_log log = {};
        const rect bounds = rect::at(math::vec2(20.0f, 100.0f), math::vec2(100.0f, 22.0f));
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                log.add(number_field("value", value, {}, bounds));
            });
        };
        press(frame, math::vec2(40.0f, 111.0f), draw);
        frame.set_mouse(math::vec2(90.0f, 111.0f), true);
        draw();
        release(frame, math::vec2(90.0f, 111.0f), draw);
        draw();
        CHECK(log == edit_log{});
        CHECK(std::isnan(value));
    }

    TEST_CASE("regression - controls-fields-10 an integer field takes one leading '+' before its digits and no more") {
        kit_test::kit_test_frame frame;
        i32 value = 3;
        edit_log log = {};
        u32 id = 0;
        const rect bounds = rect::at(math::vec2(20.0f, 100.0f), math::vec2(100.0f, 22.0f));
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                id = field_id("count");
                log.add(number_field("count", value, {}, bounds));
            });
        };
        draw();
        for (const char *refused : {"++5", "+ 5", "+-5", "-+5"}) {
            CAPTURE(refused);
            enter_text(id, refused, draw);
            CHECK(value == 3);
        }
        CHECK(log.cancelled == 4);
        enter_text(id, "+5", draw);
        CHECK(value == 5);
        enter_text(id, " +6.0 ", draw);
        CHECK(value == 6);
        CHECK(log.committed == 2);
    }

    TEST_CASE("regression - controls-fields-12 a single rounds to the nearest one, past its range's edge to infinity") {
        std::array<char, 64> buffer = {};
        const f64 singleMax = static_cast<f64>(std::numeric_limits<f32>::max());
        const f64 overflow = 0x1.ffffffp127;    // 2^128 - 2^103: FLT_MAX plus half its ulp
        const f64 belowOverflow = std::nextafter(overflow, 0.0);
        constexpr std::string_view MAX_DIGITS = "340282346638528859811704183484516925440";
        CHECK(format_number(singleMax, 0, true, buffer) == MAX_DIGITS);
        // Less than half an ulp past FLT_MAX a single is FLT_MAX, as IEEE 754 rounds it: the conversion never casts
        // a value past the range, and never sends one that rounds into it to the infinity.
        CHECK(format_number(belowOverflow, 0, true, buffer) == MAX_DIGITS);
        CHECK(format_number(-belowOverflow, 1, true, buffer) == "-340282346638528859811704183484516925440.0");
        CHECK(format_number(belowOverflow, -1, true, buffer) == "3.4028235e+38");
        // From half an ulp on it is the infinity: the tie goes to the even significand, which lies past FLT_MAX.
        CHECK(format_number(overflow, 0, true, buffer) == "inf");
        CHECK(format_number(-overflow, 2, true, buffer) == "-inf");
        CHECK(format_number(1e300, 2, true, buffer) == "inf");
        CHECK(format_number(-1e300, 3, true, buffer) == "-inf");
        CHECK(format_number(1e300, -1, true, buffer) == "inf");
        // Within the range the decimals still apply.
        CHECK(format_number(3.0e38, 0, true, buffer).size() == 39);
        CHECK(format_number(1.5, 2, true, buffer) == "1.50");
    }

    TEST_CASE("regression - controls-fields-12 an f32 field reads its largest value's shortest text back exactly") {
        kit_test::kit_test_frame frame;
        f32 value = 0.0f;
        u32 id = 0;
        const rect bounds = rect::at(math::vec2(20.0f, 100.0f), math::vec2(160.0f, 22.0f));
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                id = field_id("single");
                (void) number_field("single", value, {}, bounds);
            });
        };
        draw();
        // FLT_MAX shows as "3.4028235e+38", a little more than FLT_MAX once read as a double: as a single it is
        // FLT_MAX again.
        enter_text(id, "3.4028235e38", draw);
        CHECK(value == std::numeric_limits<f32>::max());
        CHECK(frame.kit().record().text_of(recorded(frame, "##single")) == "3.4028235e+38");
        enter_text(id, "-3.4028235e+38", draw);
        CHECK(value == std::numeric_limits<f32>::lowest());
        // Past half an ulp beyond it, the single's infinity, as a float parse gives.
        enter_text(id, "3.4028236e38", draw);
        CHECK(value == std::numeric_limits<f32>::infinity());
    }

    TEST_CASE("regression - verifyB-5 a fixed-decimals text longer than its buffer falls back to scientific notation") {
        std::array<char, 64> buffer = {};
        CHECK(format_number(1e300, 2, false, buffer) == "1.00e+300");
        CHECK(format_number(-1e300, 3, false, buffer) == "-1.000e+300");
        // The longest text of any value is 25 bytes: the lowest double with 17 decimals.
        std::array<char, 25> longest = {};
        CHECK(format_number(std::numeric_limits<f64>::lowest(), 17, false, longest) == "-1.79769313486231571e+308");
        CHECK(format_number(std::numeric_limits<f64>::lowest(), 30, false, longest) == "-1.79769313486231571e+308");
        // A fixed text that fills the buffer exactly stays fixed; one a byte longer falls back, a single's too; a
        // buffer too small for either gets nothing.
        std::array<char, 9> nine = {};
        CHECK(format_number(123456.78, 2, false, nine) == "123456.78");
        CHECK(format_number(1234567.8, 2, false, nine) == "1.23e+06");
        CHECK(format_number(12345678.0, 1, true, nine) == "1.2e+07");
        std::array<char, 7> seven = {};
        CHECK(format_number(1234567.8, 2, false, seven).empty());

        // A field shows it, and its edit starts from it.
        kit_test::kit_test_frame frame;
        f64 value = 1e300;
        u32 id = 0;
        const rect bounds = rect::at(math::vec2(20.0f, 100.0f), math::vec2(160.0f, 22.0f));
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                id = field_id("huge");
                (void) number_field("huge", value, {.decimals = 2}, bounds);
            });
        };
        draw();
        CHECK(frame.kit().record().text_of(recorded(frame, "##huge")) == "1.00e+300");
        enter_on(id);
        draw();
        draw();
        CHECK(frame.kit().edits().buffer() == "1.00e+300");
    }

    TEST_CASE("regression - controls-fields-13 an edit begun in one ImGui context is forgotten in another") {
        kit_test::kit_test_frame frame;
        std::string value = "old";
        edit_log log = {};
        u32 id = 0;
        const rect bounds = rect::at(math::vec2(20.0f, 20.0f), math::vec2(200.0f, 22.0f));
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                id = field_id("name");
                log.add(text_field("name", value, {}, bounds));
            });
        };
        draw();
        enter_on(id);
        draw();
        draw();
        kit_test::type_text("new");
        draw();
        edit_session &session = frame.kit().edits();
        REQUIRE(session.owns(id));
        REQUIRE(session.buffer() == "new");

        // The same kit context in another ImGui context: the edit's id means nothing there, so it is forgotten, and
        // the text is never written into whatever has that id there.
        ImGuiContext *const home = ImGui::GetCurrentContext();
        ImGuiContext *const other = ImGui::CreateContext();
        ImGui::SetCurrentContext(other);
        edit_result result = {};
        CHECK_FALSE(session.collect(id, value, result));
        CHECK(result == edit_result{});
        CHECK(session.owner() == 0);
        CHECK(session.pending_owner() == 0);
        CHECK_FALSE(session.dragging(id));
        CHECK(value == "old");
        ImGui::SetCurrentContext(home);
        ImGui::DestroyContext(other);

        // Back home the field paints its value; ImGui lets go of the edit nobody draws.
        draw();
        draw();
        CHECK(value == "old");
        CHECK(log.committed == 0);
        CHECK(active_id() != id);
    }

    TEST_CASE("regression - verifyB-1 an edit open when its ImGui context is destroyed never reaches a later context") {
        context_recycler recycler;
        kit_context kit;
        const current_kit_scope current(kit);
        std::string value = "old";
        edit_log log = {};
        u32 id = 0;
        const rect bounds = rect::at(math::vec2(20.0f, 20.0f), math::vec2(200.0f, 22.0f));
        const auto draw = [&](editor::ui::imgui_frame_scope &scope) {
            kit_frame(scope, kit, [&] {
                id = field_id("name");
                log.add(text_field("name", value, {}, bounds));
            });
        };
        const ImGuiContext *first = nullptr;
        {
            editor::ui::imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
            first = scope.context();
            kit.apply_theme(kit_test::builtin("Midnight"));
            draw(scope);
            enter_on(id);
            draw(scope);
            draw(scope);
            kit_test::type_text("new");
            draw(scope);
            REQUIRE(kit.edits().owns(id));
            REQUIRE(kit.edits().buffer() == "new");
            recycler.keep(first);
        }
        // The context went with the edit open (an editor layer detached, a project switch): its shutdown forgot it.
        CHECK(kit.edits().owner() == 0);
        CHECK(kit.edits().buffer().empty());

        // A new context at the very same address is another context: the old edit's text is never committed into
        // the field that has its id there, which paints its value and starts nothing.
        editor::ui::imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        REQUIRE(scope.context() == first);
        kit.apply_theme(kit_test::builtin("Midnight"));
        draw(scope);
        draw(scope);
        CHECK(value == "old");
        CHECK(log.started == 1);
        CHECK(log.committed == 0);
        CHECK(log.cancelled == 0);
        CHECK(active_id() != id);
        CHECK(kit.edits().owner() == 0);

        // The session follows the new context: an edit there works as ever.
        enter_text(id, "newer", [&] {
            draw(scope);
        });
        CHECK(value == "newer");
        CHECK(log.committed == 1);
    }
}

// Phase 3's fields (docs/design/04b_editor_widget_kit.md 3.16.4, 3.16.11): the MIXED mark, units and angle fields,
// unsigned fields, tagless and channel vectors, enum and reference fields, and the colour swatch's popup that edits.

namespace {
    /// <summary>
    /// The texts of the record's items, joined with " | " (to look for one).
    /// </summary>
    [[nodiscard]] bool recorded_text(kit_test::kit_test_frame &frame, std::string_view text) {
        for (const record_item &item : frame.kit().record().items()) {
            if (frame.kit().record().text_of(item) == text) {
                return true;
            }
        }
        return false;
    }

    /// <summary>
    /// The vertices of a draw list in exactly this colour inside 'area' (edges included).
    /// </summary>
    [[nodiscard]] usize colour_in(const ImDrawList &list, const theme_colour &colour, const rect &area) {
        const ImU32 packed = IM_COL32(colour.r, colour.g, colour.b, colour.a);
        usize count = 0;
        for (const ImDrawVert &vertex : list.VtxBuffer) {
            const bool inside = vertex.pos.x >= area.min.x && vertex.pos.x <= area.max.x &&
              vertex.pos.y >= area.min.y && vertex.pos.y <= area.max.y;
            count += vertex.col == packed && inside ? 1 : 0;
        }
        return count;
    }

    /// <summary>
    /// The last frame's popup list row with this text (an open enum field's name); fails the case when there is none.
    /// </summary>
    [[nodiscard]] record_item list_row_named(kit_test::kit_test_frame &frame, std::string_view text) {
        for (const record_item &item : frame.kit().record().items()) {
            if (item.kind == widget_kind::LIST_ROW && frame.kit().record().text_of(item) == text) {
                return item;
            }
        }
        FAIL("no list row " << text);
        return {};
    }

    /// <summary>
    /// A click at 'point': hovered for two frames, down for one, up for one, then one more (a popup's first frame).
    /// </summary>
    void click_at(kit_test::kit_test_frame &frame, const math::vec2 &point, const std::function<void()> &draw) {
        press(frame, point, draw);
        release(frame, point, draw);
        draw();
    }
}

TEST_SUITE("editor/kit/fields") {
    TEST_CASE("fields - MIXED: a faint dash for the value, an edit starts empty, and Enter on it changes nothing") {
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        std::string value = "Cell (19)";
        edit_log log = {};
        const rect bounds = rect::at(math::vec2(106.0f, 60.0f), math::vec2(198.0f, 22.0f));
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                log.add(text_field("name", value, {.marks = field_mark_flags::MIXED}, bounds));
            });
        };
        frame.set_mouse(math::vec2(600.0f, 500.0f), false);
        draw();
        const ImGuiWindow *window = frame.frame([&] {
            (void) text_field("name", value, {.marks = field_mark_flags::MIXED}, bounds);
        });
        // The dash: ICON_TINY across, LINE_WIDTH thick, at the text's start and the field's middle.
        const ImDrawList &mixedList = kit_test::window_draw_list(window);
        const rect dash = kit_test::vertex_bounds(mixedList, colour_of(frame, colour_token::FAINT));
        CHECK(dash == rect{math::vec2(112.0f, 71.0f), math::vec2(122.0f, 72.0f)});
        // The value is not drawn, though it is recorded (the AI's and the tests' view of the field).
        CHECK(kit_test::count_vertices(mixedList, colour_of(frame, colour_token::STRONG)) == 0);
        CHECK(frame.kit().record().text_of(recorded(frame, "##name")) == "Cell (19)");

        // An edit starts from an empty text; Enter on it changes nothing.
        enter_on(recorded(frame, "##name").id);
        draw();
        draw();
        CHECK(frame.kit().edits().owns(recorded(frame, "##name").id));
        CHECK(frame.kit().edits().buffer().empty());
        tap(ImGuiKey_Enter, draw);
        CHECK(value == "Cell (19)");
        CHECK(log == edit_log{.started = 1, .cancelled = 1});
        // A typed value is every selected entity's.
        enter_text(recorded(frame, "##name").id, "Wall", draw);
        CHECK(value == "Wall");
        CHECK(log.committed == 1);

        // Disabled, the dash dims with the rest.
        const ImGuiWindow *dimmed = frame.frame([&] {
            const disabled_scope disabled(true);
            (void) text_field("name", value, {.marks = field_mark_flags::MIXED}, bounds);
        });
        const ImDrawList &drawList = kit_test::window_draw_list(dimmed);
        CHECK(kit_test::vertex_bounds(drawList, colour_of(frame, colour_token::DISABLED_TEXT)) ==
          rect{math::vec2(112.0f, 71.0f), math::vec2(122.0f, 72.0f)});
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("text_field - values that differ in a read-only field take no caret and keep the arrow pointer") {
        kit_test::kit_test_frame frame;
        std::string value = "[2,5,8]";
        edit_log log = {};
        const rect bounds = rect::at(math::vec2(106.0f, 60.0f), math::vec2(198.0f, 22.0f));
        field_mark_flags marks = field_mark_flags::READ_ONLY;
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                log.add(text_field("items", value, {.marks = marks}, bounds));
            });
        };
        const auto owned = [&] { return frame.kit().edits().owns(recorded(frame, "##items").id); };
        // One value nobody may change is still text to select and to copy.
        click_at(frame, bounds.centre(), draw);
        CHECK(owned());
        CHECK(ImGui::GetMouseCursor() == ImGuiMouseCursor_TextInput);
        tap(ImGuiKey_Escape, draw);
        REQUIRE_FALSE(owned());
        // Several have no one text, so neither a click nor the keyboard finds any.
        marks |= field_mark_flags::MIXED;
        log = {};
        click_at(frame, bounds.centre(), draw);
        CHECK_FALSE(owned());
        CHECK(ImGui::GetMouseCursor() == ImGuiMouseCursor_Arrow);
        enter_on(recorded(frame, "##items").id);
        draw();
        draw();
        CHECK_FALSE(owned());
        CHECK(log == edit_log{});
        CHECK(value == "[2,5,8]");
    }

    TEST_CASE("number_field - MIXED: a typed value commits, a drag writes from the value given and shows it") {
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        f64 value = 2.0;
        edit_log log = {};
        const rect bounds = rect::at(math::vec2(106.0f, 60.0f), math::vec2(60.0f, 22.0f));
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                log.add(number_field("adjacent", value, {.speed = 1.0, .marks = field_mark_flags::MIXED}, bounds));
            });
        };
        frame.set_mouse(math::vec2(600.0f, 500.0f), false);
        draw();
        CHECK(frame.kit().record().text_of(recorded(frame, "##adjacent")) == "2");
        // A text edit starts from the dash, all selected. It stands for each one's own value: nothing changes.
        enter_on(recorded(frame, "##adjacent").id);
        draw();
        draw();
        CHECK(frame.kit().edits().buffer() == "—");
        tap(ImGuiKey_Enter, draw);
        CHECK(value == 2.0);
        CHECK(log.cancelled == 1);
        enter_text(recorded(frame, "##adjacent").id, "5", draw);
        CHECK(value == 5.0);
        CHECK(log.committed == 1);

        // A drag starts from the value given and shows the value it writes while it lasts.
        value = 2.0;
        wait(draw);
        press(frame, bounds.centre(), draw);
        frame.set_mouse(bounds.centre() + math::vec2(30.0f, 0.0f), true);
        draw();
        CHECK(value > 2.0);
        const ImGuiWindow *dragging = frame.frame([&] {
            log.add(number_field("adjacent", value, {.speed = 1.0, .marks = field_mark_flags::MIXED}, bounds));
        });
        const theme_colour faint = colour_of(frame, colour_token::FAINT);
        CHECK(kit_test::count_vertices(kit_test::window_draw_list(dragging), faint) == 0);
        release(frame, bounds.centre() + math::vec2(30.0f, 0.0f), draw);
        CHECK(log.committed == 2);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("number_field - a sum is worked out, * and / before + and -, brackets first, spaces anywhere") {
        kit_test::kit_test_frame frame;
        f64 value = 0.0;
        typed_log log = {};
        u32 id = 0;
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                id = field_id("value");
                log.add(number_field("value", value, {}, SUM_BOUNDS));
            });
        };
        draw();
        constexpr std::array<std::pair<const char *, f64>, 21> SUMS = {{
            {"350+200", 550.0}, {"-5+10", 5.0}, {"2 + 3 * 4", 14.0}, {"(2 + 3) * 4", 20.0}, {"20 - 5 - 3", 12.0},
            {"20 / 2 / 5", 2.0}, {"5 - -3", 8.0}, {"5--3", 8.0}, {"2 * -3", -6.0}, {"- 5 + 1", -4.0},
            {"-(2 + 3)", -5.0}, {"+(2)", 2.0}, {"1e+5 + 1", 100001.0}, {"2e3-1", 1999.0}, {".5 + 5.", 5.5},
            {"  ( 1+1 )  ", 2.0}, {"((2))*(3)", 6.0}, {"7 / 2", 3.5}, {"1 - (2 - (3 - 4))", -2.0},
            {"10/ 4", 2.5}, {"2*3+4*5", 26.0},
        }};
        for (const auto &[text, result] : SUMS) {
            CAPTURE(text);
            value = 350.0;
            log = {};
            enter_text(id, text, draw);
            CHECK(value == result);
            CHECK(log.committed == 1);
            CHECK(log.refused == 0);
        }
        // Zero has no minus sign, whatever it was multiplied by.
        enter_text(id, "0 * -2", draw);
        CHECK(value == 0.0);
        CHECK_FALSE(std::signbit(value));
    }

    TEST_CASE("number_field - a text alone never acts on the value, and one that cannot be read keeps it") {
        kit_test::kit_test_frame frame;
        f64 value = 350.0;
        typed_log log = {};
        u32 id = 0;
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                id = field_id("value");
                log.add(number_field("value", value, {}, SUM_BOUNDS));
            });
        };
        draw();
        enter_text(id, "+200", draw);
        CHECK(value == 200.0);
        enter_text(id, "-5", draw);
        CHECK(value == -5.0);
        CHECK(log.refused == 0);
        value = 350.0;
        constexpr std::array REFUSED = {
            "*2", "/2", "+=200", "5-4sdf", "5 5", "2 +", "(2", "2)", "()", "2(3)", "(2)(3)", "5 + ++3", "5 - - - 3",
            "+ 5", "1,5 + 1", "0x10 + 1", "1 / 0", "1 / (2 - 2)", "0 / -0", "inf + 1", "nan * 0", "-inf - 1",
            "1e308 * 10", "1e999 + 1", "2 ^ 3", "50% + 1", "5 —", "— 5",
        };
        for (const char *text : REFUSED) {
            CAPTURE(text);
            log = {};
            enter_text(id, text, draw);
            CHECK(value == 350.0);
            CHECK(log.refused == 1);
            CHECK(log.cancelled == 1);
            CHECK(log.committed == 0);
        }
    }

    TEST_CASE("number_field - the dash stands for the field's own value, and alone leaves it as it is") {
        kit_test::kit_test_frame frame;
        f64 value = 0.0;
        typed_log log = {};
        u32 id = 0;
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                id = field_id("value");
                log.add(number_field("value", value, {}, SUM_BOUNDS));
            });
        };
        draw();
        constexpr std::array<std::pair<const char *, f64>, 9> SUMS = {{
            {"— +200", 208.0}, {"— -5", 3.0}, {"— * 2", 16.0}, {"(— + 1) * 2", 18.0}, {"100 - —", 92.0},
            {"—*—", 64.0}, {"-—", -8.0}, {"—/— + 1", 2.0}, {"(—)", 8.0},
        }};
        for (const auto &[text, result] : SUMS) {
            CAPTURE(text);
            value = 8.0;
            enter_text(id, text, draw);
            CHECK(value == result);
        }
        CHECK(log.refused == 0);
        CHECK(log.cancelled == 0);
        value = 8.0;
        log = {};
        for (const char *text : {"—", "  — "}) {
            CAPTURE(text);
            enter_text(id, text, draw);
            CHECK(value == 8.0);
        }
        CHECK(log.cancelled == 2);
        CHECK(log.committed == 0);
        CHECK(log.refused == 0);
        // A value that is not finite has no sum, and is replaced by a plain number.
        value = std::numeric_limits<f64>::infinity();
        enter_text(id, "— - 5", draw);
        CHECK(std::isinf(value));
        CHECK(log.refused == 1);
        enter_text(id, "5", draw);
        CHECK(value == 5.0);
    }

    TEST_CASE("number_field - the field's own unit may follow a number, and no other") {
        kit_test::kit_test_frame frame;
        f64 value = 10.0;
        i32 pixels = 3;
        typed_log log = {};
        u32 angleId = 0;
        u32 pixelId = 0;
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                angleId = field_id("angle");
                pixelId = field_id("pixels");
                log.add(number_field("angle", value, {.unit = ANGLE_UNIT}, SUM_BOUNDS));
                const rect below = rect::at(math::vec2(20.0f, 140.0f), math::vec2(100.0f, 22.0f));
                log.add(number_field("pixels", pixels, {.unit = "px"}, below));
            });
        };
        draw();
        enter_text(angleId, "45° + 90", draw);
        CHECK(value == 135.0);
        enter_text(angleId, "45 °", draw);
        CHECK(value == 45.0);
        enter_text(angleId, "—° / 2 °", draw);
        CHECK(value == 22.5);
        enter_text(pixelId, "3.5px * 2", draw);
        CHECK(pixels == 7);
        CHECK(log.refused == 0);
        for (const char *refused : {"30° 5", "°", "30°°", "5px", "45px + 90", "inf°"}) {
            CAPTURE(refused);
            log = {};
            enter_text(angleId, refused, draw);
            CHECK(value == 22.5);
            CHECK(log.refused == 1);
        }
        // Without a sum, a fraction with a unit is as little an integer as one without.
        enter_text(pixelId, "3.5 px", draw);
        CHECK(pixels == 7);
        CHECK(log.refused == 2);
    }

    TEST_CASE("number_field - the limits hold what a sum comes to, and a single refuses one past its range") {
        kit_test::kit_test_frame frame;
        f32 value = 4.0f;
        number_field_props props = {.minimum = 0.0, .maximum = 10.0};
        typed_log log = {};
        u32 id = 0;
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                id = field_id("value");
                log.add(number_field("value", value, props, SUM_BOUNDS));
            });
        };
        draw();
        enter_text(id, "— * 5", draw);
        CHECK(value == 10.0f);
        enter_text(id, "— - 20", draw);
        CHECK(value == 0.0f);
        // Only the result: a step past the limit counts in full.
        enter_text(id, "100 / 20", draw);
        CHECK(value == 5.0f);
        props = {};
        enter_text(id, "3e38 * 2", draw);
        CHECK(value == 5.0f);
        CHECK(log.refused == 1);
        enter_text(id, "3e38 * 2 / 2", draw);
        CHECK(value == 3e38f);
        CHECK(log.refused == 1);
    }

    TEST_CASE("number_field - an integer field rounds a sum, halves away from zero, and refuses what it cannot hold") {
        kit_test::kit_test_frame frame;
        i32 count = 7;
        u64 serial = 4;
        i64 large = 0;
        typed_log log = {};
        std::array<u32, 3> ids = {};
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                const auto row = [](f32 top) {
                    return rect::at(math::vec2(20.0f, top), math::vec2(200.0f, 22.0f));
                };
                ids = {field_id("count"), field_id("serial"), field_id("large")};
                log.add(number_field("count", count, {}, row(100.0f)));
                log.add(number_field("serial", serial, {}, row(130.0f)));
                log.add(number_field("large", large, {}, row(160.0f)));
            });
        };
        draw();
        constexpr std::array<std::pair<const char *, i32>, 7> SUMS = {{
            {"— / 2", 4}, {"5 / 2", 3}, {"-5 / 2", -3}, {"(2.4)", 2}, {"0.5 * 3 + 0.5", 2}, {"-7 / 4", -2},
            {"350+200", 550},
        }};
        for (const auto &[text, result] : SUMS) {
            CAPTURE(text);
            count = 7;
            enter_text(ids[0], text, draw);
            CHECK(count == result);
        }
        enter_text(ids[1], "0 - 0.4", draw);
        CHECK(serial == 0u);
        CHECK(log.refused == 0);
        // A plain fraction stays refused, and so does a sum outside the type.
        count = 7;
        for (const char *refused : {"3.5", "2147483647 + 1", "-2147483648 - 1", "7 / 0"}) {
            CAPTURE(refused);
            enter_text(ids[0], refused, draw);
            CHECK(count == 7);
        }
        serial = 4;
        enter_text(ids[1], "— - 5", draw);
        CHECK(serial == 4u);
        CHECK(log.refused == 5);
        // From 2^53 on a double stands for several integers: no sum goes there or starts there. A plain one does.
        enter_text(ids[2], "9007199254740990 + 1", draw);
        CHECK(large == 9007199254740991);
        log = {};
        enter_text(ids[2], "— + 1", draw);
        CHECK(large == 9007199254740991);
        enter_text(ids[2], "9007199254740993", draw);
        CHECK(large == 9007199254740993);
        for (const char *refused : {"— - 1", "0 * —", "9007199254740995 - 9007199254740994"}) {
            CAPTURE(refused);
            enter_text(ids[2], refused, draw);
            CHECK(large == 9007199254740993);
        }
        CHECK(log.refused == 4);
        CHECK(log.committed == 1);
    }

    TEST_CASE("number_field - the dash of a single is the decimal it shows, not the double behind it") {
        kit_test::kit_test_frame frame;
        f32 value = 0.0f;
        u32 id = 0;
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                id = field_id("value");
                (void) number_field("value", value, {}, SUM_BOUNDS);
            });
        };
        draw();
        constexpr std::array<std::tuple<f32, const char *, f32>, 4> SUMS = {{
            {1.1f, "— - 1", 0.1f}, {0.1f, "— - 0.1", 0.0f}, {-2.7f, "— + 2.7", 0.0f}, {0.3f, "— * 10 - 3", 0.0f},
        }};
        for (const auto &[start, text, result] : SUMS) {
            CAPTURE(start);
            CAPTURE(text);
            value = start;
            enter_text(id, text, draw);
            CHECK(value == result);
            CHECK(detail::typed_number(text, start, {}) == std::optional<f32>(result));
        }
    }

    TEST_CASE("work_out - brackets within brackets end at a depth, whatever is pasted") {
        const auto within = [](usize depth) {
            return std::string(depth, '(') + "2" + std::string(depth, ')');
        };
        const f64 noLimit = std::numeric_limits<f64>::infinity();
        CHECK(detail::work_out(within(64), 0.0, {}, noLimit) == std::optional<f64>(2.0));
        CHECK_FALSE(detail::work_out(within(65), 0.0, {}, noLimit).has_value());
        CHECK_FALSE(detail::work_out(std::string(200000, '('), 0.0, {}, noLimit).has_value());
        // A plain number is no sum: the field reads it, or refuses it, itself.
        CHECK_FALSE(detail::work_out("200", 0.0, {}, noLimit).has_value());
        CHECK_FALSE(detail::work_out("-5", 0.0, {}, noLimit).has_value());
    }

    TEST_CASE("number_field - the frames of a sum being typed allocate nothing") {
        kit_test::kit_test_frame frame;
        f64 value = 8.0;
        u32 id = 0;
        const std::function<void()> body = [&] {
            if (id == 0) {
                id = field_id("value");
            }
            (void) number_field("value", value, {.marks = field_mark_flags::MIXED}, SUM_BOUNDS);
        };
        const std::function<void()> draw = [&] {
            (void) frame.frame(body);
        };
        draw();
        enter_on(id);
        draw();
        draw();
        kit_test::type_text("(— + 1) * 2");
        for (i32 warm = 0; warm < 4; ++warm) {
            draw();
        }
        REQUIRE(frame.kit().edits().buffer() == "(— + 1) * 2");
        CONJURE_CHECK_NO_ALLOCATIONS(draw());
        CHECK(value == 8.0);
        tap(ImGuiKey_Enter, draw);
        CHECK(value == 18.0);
    }

    TEST_CASE("typed_text_reader - it is asked about each number a field reads, by its component, and can refuse it") {
        kit_test::kit_test_frame frame;
        noted_texts reader = {};
        std::array<f32, 3> values = {1.0f, 2.0f, 3.0f};
        typed_log log = {};
        u32 id = 0;
        const rect bounds = rect::at(math::vec2(20.0f, 100.0f), math::vec2(240.0f, 22.0f));
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                frame.kit().edits().read_typed(&reader);
                log.add(vector_field("position", values, {}, bounds));
                frame.kit().edits().read_typed(nullptr);
            });
        };
        draw();
        id = recorded(frame, "##y").id;
        enter_text(id, "— + 2", draw);
        CHECK(values == std::array<f32, 3>{1.0f, 4.0f, 3.0f});
        REQUIRE(reader.asked.size() == 1);
        CHECK(reader.asked[0] == "1: — + 2");
        // Refused: the field keeps its value, as after a text it cannot read itself.
        reader.takes = false;
        log = {};
        enter_text(id, "7", draw);
        CHECK(values[1] == 4.0f);
        CHECK(reader.asked.size() == 2);
        CHECK(log.refused == 1);
        CHECK(log.cancelled == 1);
        CHECK(log.committed == 0);
        // Nobody is asked about a text that is no number, or about the dash alone.
        enter_text(id, "5-4sdf", draw);
        enter_text(id, "—", draw);
        CHECK(reader.asked.size() == 2);
        // Nor about one that ends a keyboard tweak: its dash is the value the tweak reached, for every object.
        ImGui::ActivateItemByID(id);
        draw();
        tap(ImGuiKey_RightArrow, draw);
        const f32 tweaked = values[1];
        REQUIRE(tweaked != 4.0f);
        enter_on(id);
        draw();
        draw();
        kit_test::type_text("— + 1");
        draw();
        tap(ImGuiKey_Enter, draw);
        CHECK(values[1] == doctest::Approx(tweaked + 1.0f));
        CHECK(reader.asked.size() == 2);
    }

    TEST_CASE("colour_forms - type_channel types into a channel as its form shows it, within its limits") {
        const auto typed = [](std::string_view form, std::array<f32, 3> colour, usize index, std::string_view text,
                              bool hdr) {
            REQUIRE(detail::type_channel(form, colour, index, text, hdr));
            return colour;
        };
        using rgb = std::array<f32, 3>;
        const rgb colour = {0.25f, 0.5f, 0.75f};
        CHECK(typed("rgba", colour, 1, "— / 2", false) == rgb{0.25f, 0.25f, 0.75f});
        CHECK(typed("", colour, 1, "— * 3", false) == rgb{0.25f, 1.0f, 0.75f});
        CHECK(typed("rgba", colour, 1, "— * 3", true) == rgb{0.25f, 1.5f, 0.75f});
        // 0.25 is byte 64, and the channels left alone keep what they hold.
        CHECK(typed("rgba255", colour, 0, "— + 10", false) == rgb{74.0f / 255.0f, 0.5f, 0.75f});
        CHECK(typed("rgba255", colour, 0, "—", false) == colour);
        const rgb green = typed("hsva", {1.0f, 0.0f, 0.0f}, 0, "— + 120°", false);
        CHECK(green[0] == doctest::Approx(0.0f));
        CHECK(green[1] == doctest::Approx(1.0f));
        CHECK(green[2] == doctest::Approx(0.0f));
        // A grey has no hue of its own. The one its row shows is taken where the caller knows it.
        rgb grey = {0.5f, 0.5f, 0.5f};
        hsv_colour shown = {.h = 120.0f / 360.0f, .s = 0.0f, .v = 0.5f};
        REQUIRE(detail::type_channel("hsva", grey, 1, "100", false, &shown));
        CHECK(grey[0] == doctest::Approx(0.0f));
        CHECK(grey[1] == doctest::Approx(0.5f));
        CHECK(shown == hsv_colour{.h = 120.0f / 360.0f, .s = 1.0f, .v = 0.5f});
        // The caller hears what a colour can't hold: the hue of a grey here.
        rgb unchanged = {0.5f, 0.5f, 0.5f};
        shown = {.h = 0.0f, .s = 0.0f, .v = 0.5f};
        REQUIRE(detail::type_channel("hsva", unchanged, 0, "180", false, &shown));
        CHECK(unchanged == rgb{0.5f, 0.5f, 0.5f});
        CHECK(shown.h == 0.5f);
        CHECK(typed("integer", {0.0f, 0.0f, 1.0f}, 0, "— + 256", false) == rgb{0.0f, 1.0f / 255.0f, 1.0f});
        rgb kept = colour;
        CHECK_FALSE(detail::type_channel("integer", kept, 0, "16777215 + 1", false));
        CHECK_FALSE(detail::type_channel("rgba", kept, 0, "— / 0", false));
        CHECK_FALSE(detail::type_channel("rgba", kept, 0, "inf", true));
        CHECK_FALSE(detail::type_channel("hsva", kept, 0, "5-4sdf", false));
        CHECK_FALSE(detail::type_channel("rgba", kept, 3, "1", false));
        CHECK(kept == colour);
    }

    TEST_CASE("number_field - a unit after the value where both fit, never cutting the value, never in the edit") {
        kit_test::kit_test_frame frame;
        // The bundled fonts, so the unit's glyphs are drawn.
        const theme &midnight = kit_test::builtin("Midnight");
        const std::array<std::filesystem::path, 1> folders = {editor_test::bundled_font_folder()};
        CONJURE_REQUIRE_OK(frame.kit().type().try_rebuild(midnight, 1.0f, folders));
        const text_metrics &metrics = frame.kit().metrics();
        f32 angle = 90.0f;
        f32 width = 60.0f;
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                const rect bounds = rect::at(math::vec2(100.0f, 60.0f), math::vec2(width, 22.0f));
                (void) number_field("angle", angle, {.unit = ANGLE_UNIT}, bounds);
            });
        };
        draw();
        // "90" then "°" in muted: the record holds both texts.
        CHECK(frame.kit().record().text_of(recorded(frame, "##angle")) == "90 \xC2\xB0");
        CHECK(recorded(frame, "##angle").text == colour_token::STRONG);
        const auto unit_ink = [&] {
            const ImGuiWindow *window = frame.frame([&] {
                const rect area = rect::at(math::vec2(100.0f, 60.0f), math::vec2(width, 22.0f));
                (void) number_field("angle", angle, {.unit = ANGLE_UNIT}, area);
            });
            return kit_test::count_vertices(kit_test::window_draw_list(window), colour_of(frame, colour_token::MUTED));
        };
        CHECK(unit_ink() > 0);
        // A value as wide as the field's text area keeps all its room: no unit.
        angle = -179.25f;
        width = 6.0f * 2.0f + metrics.measure(type_role::MONO, "-179.25").x;
        draw();
        CHECK(frame.kit().record().text_of(recorded(frame, "##angle")) == "-179.25");
        CHECK(unit_ink() == 0);
        // The edit is the number alone, and so is what it parses.
        width = 120.0f;
        angle = 45.0f;
        draw();
        enter_on(recorded(frame, "##angle").id);
        draw();
        draw();
        CHECK(frame.kit().edits().buffer() == "45");
        tap(ImGuiKey_Escape, draw);
        enter_text(recorded(frame, "##angle").id, "30", draw);
        CHECK(angle == 30.0f);
    }

    TEST_CASE("regression - phase5 integration a vector component shows the mockup's -1.25 whole at every UI scale") {
        // The 150 % goldens: the inspector's Position read "-1.…". "-1.25" fits a 48 px component's text area at
        // 100 % by 0.7 px, and the code font's advances, snapped to whole pixels at each raster size, outgrow the
        // scaled area at 125 % and 150 %. A number at rest may run into the outer half of its right padding first.
        kit_test::kit_test_frame frame(math::vec2(800.0f, 200.0f));
        const theme &midnight = kit_test::builtin("Midnight");
        const std::array<std::filesystem::path, 1> folders = {editor_test::bundled_font_folder()};
        for (const f32 scale : {1.0f, 1.25f, 1.5f, 2.0f}) {
            CAPTURE(scale);
            frame.kit().apply_theme(midnight, scale);
            CONJURE_REQUIRE_OK(frame.kit().type().try_rebuild(midnight, scale, folders));
            frame.kit().set_metrics(nullptr);
            const token_set &tokens = frame.kit().tokens();
            // A component of the inspector's 198 px value slot: three tags and two gaps leave three fields.
            const f32 slot = 198.0f * scale;
            const f32 tags = 3.0f * tokens.px(metric::AXIS_TAG_WIDTH);
            const f32 gaps = 2.0f * tokens.px(metric::GAP_VECTOR);
            const f32 component = (slot - tags - gaps) / 3.0f;
            f32 value = -1.25f;
            const auto glyph_ink = [&](f32 width) {
                const ImGuiWindow *window = frame.frame([&] {
                    const rect bounds = rect::at(math::vec2(100.0f, 60.0f), math::vec2(width, 22.0f * scale));
                    (void) number_field("x", value, {}, bounds);
                });
                const theme_colour ink = colour_of(frame, colour_token::STRONG);
                return kit_test::count_vertices(kit_test::window_draw_list(window), ink);
            };
            const usize whole = glyph_ink(300.0f);
            REQUIRE(whole > 0);
            CHECK(glyph_ink(component) == whole);
            // A number that does not fit is still cut, inside the field's edge.
            value = -12345.25f;
            CHECK(glyph_ink(component) < glyph_ink(300.0f));
        }
    }

    TEST_CASE("regression - phase5 images I a unit stands a space after its number, the degree sign joins it") {
        // The v11 images: "13px" and "5px" (the field's unit glued on) beside the Profiler's "0.05 ms" and "16.67 ms".
        // One house rule now, as SI writes it: a space between a number and its unit, the angle's degree sign joined.
        kit_test::kit_test_frame frame;
        const theme &midnight = kit_test::builtin("Midnight");
        const std::array<std::filesystem::path, 1> folders = {editor_test::bundled_font_folder()};
        CONJURE_REQUIRE_OK(frame.kit().type().try_rebuild(midnight, 1.0f, folders));
        const text_metrics &metrics = frame.kit().metrics();
        const f32 space = metrics.measure(type_role::MONO, " ").x;
        REQUIRE(space > 0.0f);
        i32 size = 13;
        f32 width = 120.0f;
        std::string_view unit = "px";
        const auto inks = [&] {
            const ImGuiWindow *window = frame.frame([&] {
                const rect bounds = rect::at(math::vec2(100.0f, 60.0f), math::vec2(width, 22.0f));
                (void) number_field("size", size, {.unit = unit}, bounds);
            });
            const ImDrawList &list = kit_test::window_draw_list(window);
            return std::pair<rect, rect>(
              kit_test::vertex_bounds(list, colour_of(frame, colour_token::STRONG)),
              kit_test::vertex_bounds(list, colour_of(frame, colour_token::MUTED))
            );
        };
        (void) inks();
        // "13", a space, "px": the unit starts past the space after the value's last cell.
        auto [value, suffix] = inks();
        REQUIRE_FALSE(value.empty());
        REQUIRE_FALSE(suffix.empty());
        const f32 valueEnd = 100.0f + 6.0f + metrics.measure(type_role::MONO, "13").x;
        CHECK(suffix.min.x >= valueEnd + space - 1.0f);
        CHECK(value.max.x <= valueEnd + 0.5f);
        // Where the value and the unit fit but not the space between them, the unit is left out, the value whole.
        width = 6.0f * 2.0f + metrics.measure(type_role::MONO, "13px").x + 0.5f;
        std::tie(value, suffix) = inks();
        CHECK_FALSE(value.empty());
        CHECK(suffix.empty());
        // The degree sign joins its number: no space before it.
        f32 angle = 90.0f;
        width = 120.0f;
        const ImGuiWindow *window = frame.frame([&] {
            const rect bounds = rect::at(math::vec2(100.0f, 60.0f), math::vec2(width, 22.0f));
            (void) number_field("angle", angle, {.unit = ANGLE_UNIT}, bounds);
        });
        const ImDrawList &list = kit_test::window_draw_list(window);
        const rect degree = kit_test::vertex_bounds(list, colour_of(frame, colour_token::MUTED));
        REQUIRE_FALSE(degree.empty());
        CHECK(degree.min.x < 100.0f + 6.0f + metrics.measure(type_role::MONO, "90").x + space * 0.5f);
    }

    TEST_CASE("number_field - u64 fields reach every value, refuse signs and fractions, and keep their limits") {
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        u64 value = std::numeric_limits<u64>::max();
        number_field_props props = {.speed = 1.0};
        edit_log log = {};
        const rect bounds = rect::at(math::vec2(100.0f, 60.0f), math::vec2(240.0f, 22.0f));
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                log.add(number_field("count", value, props, bounds));
            });
        };
        draw();
        CHECK(frame.kit().record().text_of(recorded(frame, "##count")) == "18446744073709551615");
        enter_text(recorded(frame, "##count").id, "18446744073709551614", draw);
        CHECK(value == std::numeric_limits<u64>::max() - 1);
        enter_text(recorded(frame, "##count").id, "+42", draw);
        CHECK(value == 42u);
        enter_text(recorded(frame, "##count").id, "1e3", draw);
        CHECK(value == 1000u);
        // A sign, a fraction or a value past the type: refused, the value kept.
        for (const char *refused : {"-1", "2.5", "18446744073709551616", "++3", "-1e3", "nan", "inf"}) {
            CAPTURE(refused);
            enter_text(recorded(frame, "##count").id, refused, draw);
            CHECK(value == 1000u);
        }
        // A minus sign on zero reads as zero.
        enter_text(recorded(frame, "##count").id, "-0", draw);
        CHECK(value == 0u);
        // The limits: their whole numbers.
        props.minimum = 2.5;
        props.maximum = 10.5;
        enter_text(recorded(frame, "##count").id, "1", draw);
        CHECK(value == 3u);
        enter_text(recorded(frame, "##count").id, "99", draw);
        CHECK(value == 10u);
        // A drag in whole steps, and Escape puts the exact start back, past i64's range too.
        props = {.speed = 1.0};
        value = std::numeric_limits<u64>::max() - 5;
        wait(draw);
        press(frame, bounds.centre(), draw);
        frame.set_mouse(bounds.centre() - math::vec2(20.0f, 0.0f), true);
        draw();
        CHECK(value < std::numeric_limits<u64>::max() - 5);
        tap(ImGuiKey_Escape, draw);
        release(frame, bounds.centre() - math::vec2(20.0f, 0.0f), draw);
        CHECK(value == std::numeric_limits<u64>::max() - 5);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("vector_field - channels have coloured lines without letters, NONE has no tags, and mixed bits "
      "mark single components") {
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        const token_set &tokens = frame.kit().tokens();
        std::array<f32, 4> values = {1.0f, 0.5f, 0.25f, 1.0f};
        const rect bounds = rect::at(math::vec2(106.0f, 60.0f), math::vec2(266.0f, 22.0f));
        const ImGuiWindow *channelWindow = frame.frame([&] {
            (void) vector_field("colour", values, {.tags = vector_tags::CHANNELS}, bounds);
        });
        CHECK(frame.kit().record().text_of(recorded(frame, "colour")).empty());
        CHECK(recorded(frame, "##x").bounds.min.x == 106.0f + 4.0f);
        const auto placed = arrange_vector(4, bounds, tokens, vector_tags::CHANNELS);
        const auto &list = kit_test::window_draw_list(channelWindow);
        constexpr std::array INKS = {
            colour_token::AXIS_X, colour_token::AXIS_Y, colour_token::AXIS_Z, colour_token::MUTED,
        };
        for (usize i = 0; i < INKS.size(); ++i) {
            CAPTURE(i);
            const auto box = placed.box(i * 2);
            CHECK(box.extent == 4.0f);
            const rect tag = rect::at(math::vec2(box.start, bounds.min.y), math::vec2(4.0f, 22.0f));
            CHECK(colour_in(list, colour_of(frame, INKS[i]), tag) > 0);
        }

        // No tags: the components are plain fields, rounded on both sides, GAP_ROW apart across the whole width.
        const row_arrangement untagged = arrange_vector(4, bounds, tokens, vector_tags::NONE);
        CHECK(untagged.count == 8);
        CHECK(untagged.box(0).extent == 0.0f);
        CHECK(untagged.box(1).start == 106.0f);
        CHECK(untagged.box(1).extent == (266.0f - 18.0f) / 4.0f);
        CHECK(untagged.box(3).start == 106.0f + (266.0f - 18.0f) / 4.0f + 6.0f);
        (void) frame.frame([&] {
            (void) vector_field("row", values, {.tags = vector_tags::NONE, .mixed = 0b0100}, bounds);
        });
        CHECK(frame.kit().record().text_of(recorded(frame, "row")).empty());
        CHECK(recorded(frame, "##x").bounds.min.x == 106.0f);
        // Only the third component shows the dash; its value is still recorded.
        CHECK(frame.kit().record().text_of(recorded(frame, "##x")) == "1");
        CHECK(frame.kit().record().text_of(recorded(frame, "##z")) == "0.25");
        const ImGuiWindow *window = frame.frame([&] {
            (void) vector_field("row", values, {.tags = vector_tags::NONE, .mixed = 0b0100}, bounds);
        });
        const theme_colour faintColour = colour_of(frame, colour_token::FAINT);
        const rect faint = kit_test::vertex_bounds(kit_test::window_draw_list(window), faintColour);
        CHECK(faint.min.x >= recorded(frame, "##z").bounds.min.x);
        CHECK(faint.max.x <= recorded(frame, "##z").bounds.max.x);
        // MIXED in the marks: every component.
        const ImGuiWindow *all = frame.frame([&] {
            (void) vector_field("row", values, {.marks = field_mark_flags::MIXED, .tags = vector_tags::NONE}, bounds);
        });
        const rect everywhere = kit_test::vertex_bounds(kit_test::window_draw_list(all), faintColour);
        CHECK(everywhere.min.x < recorded(frame, "##y").bounds.min.x);
        CHECK(everywhere.max.x > recorded(frame, "##z").bounds.max.x);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("vector_field - persisted bits mark single components") {
        // editor UX round 2, item 14f: a pin on one component of a vector (position.y) shows the persist border on that
        // component's field alone; PERSISTED in the marks still marks every one (the whole value kept).
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        std::array<f32, 3> position = {1.0f, 2.0f, 3.0f};
        const rect bounds = rect::at(math::vec2(106.0f, 60.0f), math::vec2(189.0f, 22.0f));
        const auto lines = [&](const vector_field_props &props) {
            (void) frame.frame([&] {
                (void) vector_field("position", position, props, bounds);
            });
            return std::array<colour_token, 3>{
              recorded(frame, "##x").line, recorded(frame, "##y").line, recorded(frame, "##z").line,
            };
        };
        frame.set_mouse(math::vec2(700.0f, 500.0f), false);
        const std::array<colour_token, 3> none = lines({});
        CHECK(none[0] != colour_token::PERSIST);
        CHECK(none[1] != colour_token::PERSIST);
        CHECK(none[2] != colour_token::PERSIST);
        const std::array<colour_token, 3> second = lines({.persisted = 0b010});
        CHECK(second[0] == none[0]);
        CHECK(second[1] == colour_token::PERSIST);
        CHECK(second[2] == none[2]);
        const std::array<colour_token, 3> ends = lines({.persisted = 0b101});
        CHECK(ends[0] == colour_token::PERSIST);
        CHECK(ends[1] == none[1]);
        CHECK(ends[2] == colour_token::PERSIST);
        const std::array<colour_token, 3> every = lines({.marks = field_mark_flags::PERSISTED});
        const std::array<colour_token, 3> allPersisted = {
          colour_token::PERSIST, colour_token::PERSIST, colour_token::PERSIST,
        };
        CHECK(every == allPersisted);
        // Bits past the components mark nothing; mixed and persisted bits combine per component.
        CHECK(lines({.persisted = 0b1000}) == none);
        (void) frame.frame([&] {
            (void) vector_field("position", position, {.mixed = 0b010, .persisted = 0b010}, bounds);
        });
        CHECK(recorded(frame, "##y").line == colour_token::PERSIST);
        CHECK(frame.kit().record().text_of(recorded(frame, "##y")) == "2");

        // Drawn, the pinned field's persist ring stays on its own field and the tags beside it: the Z tag right of the
        // ring keeps its axis colour across its middle, and the Y tag its own, with the ring at most 1 px over them.
        (void) frame.frame([&] {
            (void) vector_field("position", position, {.persisted = 0b010}, bounds);
        });
        const testing::soft_raster raster = kit_test::rasterise_last_frame(frame);
        const row_arrangement placed = arrange_vector(3, bounds, frame.kit().tokens());
        const u32 middle = static_cast<u32>(bounds.centre().y);
        const theme_colour axisY = colour_of(frame, colour_token::AXIS_Y);
        const theme_colour axisZ = colour_of(frame, colour_token::AXIS_Z);
        // The spaces between the components put a tag's edge between two pixels, so its first whole pixel counts.
        const auto first_whole = [&placed](usize box) {
            return static_cast<u32>(std::ceil(placed.box(box).start)) + 1;
        };
        for (u32 x = first_whole(4); x < static_cast<u32>(placed.box(4).end()) - 1; ++x) {
            CAPTURE(x);
            const core::rgba8 pixel = raster.pixel(x, middle - 8);
            CHECK(shows(pixel, axisZ));
        }
        for (u32 x = first_whole(2); x < static_cast<u32>(placed.box(2).end()) - 1; ++x) {
            CAPTURE(x);
            CHECK(shows(raster.pixel(x, middle - 8), axisY));
        }
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("angle_field - one angle is a number field, more a vector with axis tags, each with the degree sign") {
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        std::array<f32, 1> fov = {60.0f};
        std::array<f32, 3> euler = {0.0f, 90.0f, -45.0f};
        edit_log log = {};
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                const math::vec2 size(198.0f, 22.0f);
                log.add(angle_field("fov", fov, {}, rect::at(math::vec2(106.0f, 20.0f), size)));
                log.add(angle_field("rotation", euler, {}, rect::at(math::vec2(106.0f, 60.0f), size)));
            });
        };
        draw();
        CHECK(recorded(frame, "##fov").kind == widget_kind::NUMBER_FIELD);
        CHECK(frame.kit().record().text_of(recorded(frame, "##fov")) == "60 \xC2\xB0");
        CHECK(recorded(frame, "rotation").kind == widget_kind::VECTOR_FIELD);
        CHECK(frame.kit().record().text_of(recorded(frame, "rotation")) == "X Y Z");
        CHECK(frame.kit().record().text_of(recorded(frame, "##y")) == "90 \xC2\xB0");
        CHECK(measure(angle_field_props{.width = 80.0f}, metrics, frame.kit().tokens()) == math::vec2(80.0f, 22.0f));
        // Dragged half a degree per pixel.
        wait(draw);
        const rect fovBounds = recorded(frame, "##fov").bounds;
        press(frame, fovBounds.centre(), draw);
        frame.set_mouse(fovBounds.centre() + math::vec2(20.0f, 0.0f), true);
        draw();
        release(frame, fovBounds.centre() + math::vec2(20.0f, 0.0f), draw);
        CHECK(fov[0] > 60.0f);
        CHECK(fov[0] <= 70.0f);
        CHECK(log.committed == 1);

        // No angle, or five, asserts and draws nothing.
        conjure::testing::expect_assert asserts = {};
        std::array<f32, 5> five = {};
        (void) frame.frame([&] {
            CHECK(angle_field("none", std::span<f32>()) == edit_result{});
            CHECK(angle_field("five", five) == edit_result{});
        });
        CHECK(asserts.count() == 2);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("enum_field - the selected name, its list on a press, a chosen row commits once, the same row nothing") {
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        frame.kit().set_canary_enabled(true);
        constexpr std::array<std::string_view, 3> SPACES = {"Local", "World", "Screen"};
        usize space = 1;
        edit_log log = {};
        const rect bounds = rect::at(math::vec2(106.0f, 60.0f), math::vec2(198.0f, 22.0f));
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                const stock_canary_scope canary;
                log.add(enum_field("space", space, {.names = SPACES}, bounds));
            });
        };
        frame.set_mouse(math::vec2(600.0f, 500.0f), false);
        draw();
        const record_item &field = recorded(frame, "space");
        CHECK(field.kind == widget_kind::DROPDOWN);
        CHECK(field.fill == colour_token::SUNKEN);
        CHECK(field.text == colour_token::STRONG);
        CHECK(frame.kit().record().text_of(field) == "World");
        CHECK(measure(enum_field_props{}, metrics, frame.kit().tokens()) == math::vec2(0.0f, 22.0f));

        kit_test::kit_probe_scope probe;
        click_at(frame, bounds.centre(), draw);
        // Open: its own look (the accent edge), the list under it with every name.
        const ImGuiContext &context = *ImGui::GetCurrentContext();
        REQUIRE(context.OpenPopupStack.Size == 1);
        CHECK(recorded(frame, "space").line == colour_token::FOCUS_RING);
        CHECK(frame.kit().record().count(widget_kind::LIST_ROW) == 3);
        CHECK(recorded_text(frame, "Screen"));
        CHECK(probe.stock_items() == 0);
        CHECK(frame.last_canary().vertices == 0);
        CHECK(log == edit_log{});
        // A click on the third row chooses it: started and committed in one frame, the list closed.
        const record_item *screen = nullptr;
        for (const record_item &item : frame.kit().record().items()) {
            if (item.kind == widget_kind::LIST_ROW && frame.kit().record().text_of(item) == "Screen") {
                screen = &item;
            }
        }
        REQUIRE(screen != nullptr);
        click_at(frame, screen->bounds.centre(), draw);
        CHECK(space == 2);
        CHECK(log == edit_log{.started = 1, .committed = 1});
        CHECK(context.OpenPopupStack.Size == 0);
        CHECK(frame.kit().record().text_of(recorded(frame, "space")) == "Screen");
        // The selected row again: nothing.
        click_at(frame, bounds.centre(), draw);
        for (const record_item &item : frame.kit().record().items()) {
            if (item.kind == widget_kind::LIST_ROW && frame.kit().record().text_of(item) == "Screen") {
                screen = &item;
            }
        }
        click_at(frame, screen->bounds.centre(), draw);
        CHECK(space == 2);
        CHECK(log.committed == 1);
        // Escape (ImGui's keyboard navigation) closes it without a choice.
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        click_at(frame, bounds.centre(), draw);
        REQUIRE(context.OpenPopupStack.Size == 1);
        tap(ImGuiKey_Escape, draw);
        CHECK(context.OpenPopupStack.Size == 0);
        CHECK(log.committed == 1);
        // The keyboard: Enter on the field opens the list.
        ImGui::ActivateItemByID(recorded(frame, "space").id);
        draw();
        draw();
        CHECK(context.OpenPopupStack.Size == 1);
        tap(ImGuiKey_Escape, draw);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("enum_field - persisted ring, read-only and disabled never open, a placeholder in faint, mixed dash") {
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        constexpr std::array<std::string_view, 2> SPACES = {"Local", "World"};
        usize space = 0;
        field_mark_flags marks = field_mark_flags::PERSISTED;
        bool disabled = false;
        const rect bounds = rect::at(math::vec2(106.0f, 60.0f), math::vec2(198.0f, 22.0f));
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                const disabled_scope off(disabled);
                (void) enum_field("space", space, {.names = SPACES, .placeholder = "None", .marks = marks}, bounds);
            });
        };
        frame.set_mouse(math::vec2(600.0f, 500.0f), false);
        draw();
        const ImGuiWindow *window = frame.frame([&] {
            (void) enum_field("space", space, {.names = SPACES, .marks = marks}, bounds);
        });
        CHECK(recorded(frame, "space").line == colour_token::PERSIST);
        const theme_colour ring = colour_of(frame, colour_token::PERSIST_SOFT);
        CHECK(kit_test::count_vertices(kit_test::window_draw_list(window), ring) > 0);

        const ImGuiContext &context = *ImGui::GetCurrentContext();
        marks = field_mark_flags::READ_ONLY;
        click_at(frame, bounds.centre(), draw);
        CHECK(context.OpenPopupStack.Size == 0);
        CHECK(recorded(frame, "space").fill == colour_token::CLEAR);
        CHECK(recorded(frame, "space").text == colour_token::MUTED);
        marks = field_mark_flags::NONE;
        disabled = true;
        click_at(frame, bounds.centre(), draw);
        CHECK(context.OpenPopupStack.Size == 0);
        CHECK(recorded(frame, "space").text == colour_token::DISABLED_TEXT);
        disabled = false;

        // A value no name has shows the placeholder in faint.
        space = 7;
        draw();
        CHECK(frame.kit().record().text_of(recorded(frame, "space")) == "None");
        CHECK(recorded(frame, "space").text == colour_token::FAINT);
        // MIXED: the dash for the value; a choice still writes it. The pointer off the field (its edge would be faint).
        space = 0;
        marks = field_mark_flags::MIXED;
        frame.set_mouse(math::vec2(600.0f, 500.0f), false);
        draw();
        window = frame.frame([&] {
            (void) enum_field("space", space, {.names = SPACES, .marks = marks}, bounds);
        });
        const theme_colour faint = colour_of(frame, colour_token::FAINT);
        const rect dash = kit_test::vertex_bounds(kit_test::window_draw_list(window), faint);
        CHECK(dash == rect{math::vec2(112.0f, 71.0f), math::vec2(122.0f, 72.0f)});
        CHECK(frame.kit().record().text_of(recorded(frame, "space")) == "Local");
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("enum_field - names its enabled span marks false are greyed in its list and never chosen, while the rest "
      "can be") {
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        constexpr std::array<std::string_view, 4> COUNTS = {"Off", "2x", "4x", "8x"};
        constexpr std::array<bool, 4> NO_8X = {true, true, true, false};
        usize count = 1;
        std::span<const bool> enabled = NO_8X;
        edit_log log = {};
        const rect bounds = rect::at(math::vec2(106.0f, 60.0f), math::vec2(198.0f, 22.0f));
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                log.add(enum_field("msaa", count, {.names = COUNTS, .enabled = enabled}, bounds));
            });
        };
        const ImGuiContext &context = *ImGui::GetCurrentContext();
        frame.set_mouse(math::vec2(600.0f, 500.0f), false);
        draw();
        click_at(frame, bounds.centre(), draw);
        REQUIRE(context.OpenPopupStack.Size == 1);
        for (const std::string_view name : COUNTS) {
            CAPTURE(name);
            const record_item row = list_row_named(frame, name);
            CHECK(row.has(item_state_flags::DISABLED) == (name == "8x"));
            CHECK((row.text == colour_token::DISABLED_TEXT) == (name == "8x"));
        }
        // A click on the disabled name: nothing written or reported, the list stays open.
        click_at(frame, list_row_named(frame, "8x").bounds.centre(), draw);
        CHECK(count == 1);
        CHECK(log == edit_log{});
        CHECK(context.OpenPopupStack.Size == 1);
        // An enabled one commits once.
        click_at(frame, list_row_named(frame, "4x").bounds.centre(), draw);
        CHECK(count == 2);
        CHECK(log == edit_log{.started = 1, .committed = 1});
        CHECK(context.OpenPopupStack.Size == 0);

        // No span leaves every name enabled; a shorter one leaves the names past its end enabled.
        constexpr std::array<bool, 1> FIRST_OFF = {false};
        const std::array<std::pair<std::span<const bool>, std::string_view>, 2> spans = {{
            {std::span<const bool>(), ""},
            {FIRST_OFF, "Off"},
        }};
        for (const auto &[given, greyed] : spans) {
            CAPTURE(given.size());
            enabled = given;
            click_at(frame, bounds.centre(), draw);
            REQUIRE(context.OpenPopupStack.Size == 1);
            for (const std::string_view name : COUNTS) {
                CAPTURE(name);
                CHECK(list_row_named(frame, name).has(item_state_flags::DISABLED) == (name == greyed));
            }
            ImGui::ClosePopupToLevel(0, false);
            draw();
            REQUIRE(context.OpenPopupStack.Size == 0);
        }
        CHECK(log.committed == 1);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("enum_field - a selected name that is disabled still shows as the value, in the field's normal look") {
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        constexpr std::array<std::string_view, 4> COUNTS = {"Off", "2x", "4x", "8x"};
        constexpr std::array<bool, 4> NO_8X = {true, true, true, false};
        usize count = 3;
        edit_log log = {};
        const rect bounds = rect::at(math::vec2(106.0f, 60.0f), math::vec2(198.0f, 22.0f));
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                log.add(enum_field("msaa", count, {.names = COUNTS, .enabled = NO_8X}, bounds));
            });
        };
        frame.set_mouse(math::vec2(600.0f, 500.0f), false);
        draw();
        // The value is the file's: the name, strong, with no mark of its own.
        CHECK(frame.kit().record().text_of(recorded(frame, "msaa")) == "8x");
        CHECK(recorded(frame, "msaa").text == colour_token::STRONG);
        CHECK(recorded(frame, "msaa").fill == colour_token::SUNKEN);
        CHECK_FALSE(recorded(frame, "msaa").has(item_state_flags::DISABLED));
        // Opened, its row is disabled and not drawn selected.
        const ImGuiContext &context = *ImGui::GetCurrentContext();
        click_at(frame, bounds.centre(), draw);
        REQUIRE(context.OpenPopupStack.Size == 1);
        const record_item current = list_row_named(frame, "8x");
        CHECK(current.has(item_state_flags::DISABLED));
        CHECK(current.fill != colour_token::ACCENT_SOFT);
        CHECK(current.text == colour_token::DISABLED_TEXT);
        // Another name is chosen as ever: one commit.
        click_at(frame, list_row_named(frame, "Off").bounds.centre(), draw);
        CHECK(count == 0);
        CHECK(log == edit_log{.started = 1, .committed = 1});
        CHECK(frame.kit().record().text_of(recorded(frame, "msaa")) == "Off");
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("reference_field - the display at rest, the value itself edited, a placeholder when both are empty") {
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        std::string guid = "3c1f9e07-52d4-5b1e-8f0a-0123456789ab";
        std::string_view display = "Camera";
        edit_log log = {};
        const rect bounds = rect::at(math::vec2(106.0f, 60.0f), math::vec2(198.0f, 22.0f));
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                const reference_field_props props = {
                  .icon = "entity.camera", .display = display, .placeholder = "None", .role = type_role::MONO,
                };
                log.add(reference_field("target", guid, props, bounds));
            });
        };
        draw();
        const ImGuiWindow *window = frame.frame([&] {
            (void) reference_field("target", guid, {.icon = "entity.camera", .display = display}, bounds);
        });
        CHECK(recorded(frame, "##target").kind == widget_kind::TEXT_FIELD);
        CHECK(frame.kit().record().text_of(recorded(frame, "##target")) == "Camera");
        // The icon in muted, ICON (14) after PAD_FIELD.
        const theme_colour muted = colour_of(frame, colour_token::MUTED);
        const rect icon = kit_test::vertex_bounds(kit_test::window_draw_list(window), muted);
        CHECK(icon.min.x >= 112.0f);
        CHECK(icon.max.x <= 126.0f);
        // The edit is the value's, the guid, never the name shown.
        enter_on(recorded(frame, "##target").id);
        draw();
        draw();
        CHECK(frame.kit().edits().buffer() == guid);
        tap(ImGuiKey_Escape, draw);
        enter_on(recorded(frame, "##target").id);
        draw();
        draw();
        tap(ImGuiKey_Backspace, draw);
        tap(ImGuiKey_Enter, draw);
        CHECK(guid.empty());
        // Without a display the value shows; without either the placeholder in faint.
        display = {};
        draw();
        CHECK(recorded_text(frame, "None"));
        guid = "abc";
        draw();
        CHECK(frame.kit().record().text_of(recorded(frame, "##target")) == "abc");
        CHECK(measure(reference_field_props{.height = field_height::REGULAR}, metrics, frame.kit().tokens()) ==
          math::vec2(0.0f, 26.0f));
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("colour_swatch - the popup edits the value as hex and as channels, text that is no colour nothing") {
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        theme_colour value = {0xff, 0xe2, 0xb8, 0xff};
        edit_log log = {};
        const rect bounds = rect::at(math::vec2(106.0f, 60.0f), math::vec2(198.0f, 22.0f));
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                log.add(colour_swatch("colour", value, {}, bounds));
            });
        };
        frame.set_mouse(math::vec2(600.0f, 500.0f), false);
        draw();
        click_at(frame, bounds.centre(), draw);
        const ImGuiContext &context = *ImGui::GetCurrentContext();
        REQUIRE(context.OpenPopupStack.Size == 1);
        // The hex: a colour that parses is the value.
        const record_item *hex = frame.kit().record().find("##hex");
        REQUIRE(hex != nullptr);
        const u32 hexId = hex->id;
        enter_text(hexId, "#102030", draw);
        CHECK(value == theme_colour{0x10, 0x20, 0x30, 0xff});
        CHECK(log.started == 1);
        CHECK(log.committed == 1);
        // Text that is no colour leaves it, and reports the end as cancelled.
        REQUIRE(context.OpenPopupStack.Size == 1);
        enter_text(hexId, "#nothex", draw);
        CHECK(value == theme_colour{0x10, 0x20, 0x30, 0xff});
        CHECK(log.committed == 1);
        CHECK(log.cancelled == 1);
        // A channel typed: held within 0 to 255, a whole number.
        REQUIRE(context.OpenPopupStack.Size == 1);
        const record_item *alpha = frame.kit().record().find("##w");
        REQUIRE(alpha != nullptr);
        enter_text(alpha->id, "300", draw);
        CHECK(value.a == 255);
        enter_text(alpha->id, "127.6", draw);
        CHECK(value.a == 128);
        CHECK(value.r == 0x10);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("colour_swatch - HDR float channels: shown at their hue, edited unclamped in the popup, 3 or 4 of them") {
        // shown_colour, pure: clamped and rounded, a channel that is no number as 0, RGB opaque.
        CHECK(shown_colour(std::array<f32, 3>{1.0f, 0.5f, 0.0f}) == theme_colour{255, 128, 0, 255});
        CHECK(shown_colour(std::array<f32, 4>{2.0f, -1.0f, 0.25f, 0.5f}) == theme_colour{255, 0, 64, 128});
        const f32 nan = std::numeric_limits<f32>::quiet_NaN();
        const f32 inf = std::numeric_limits<f32>::infinity();
        CHECK(shown_colour(std::array<f32, 4>{nan, inf, -inf, 1.0f}) == theme_colour{0, 0, 0, 255});

        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        std::array<f32, 3> tint = {2.0f, 0.5f, 0.25f};
        edit_log log = {};
        const rect bounds = rect::at(math::vec2(106.0f, 60.0f), math::vec2(198.0f, 22.0f));
        const colour_swatch_props hdr = {.hdr = true};
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                log.add(colour_swatch("tint", tint, hdr, bounds));
            });
        };
        frame.set_mouse(math::vec2(600.0f, 500.0f), false);
        const ImGuiWindow *window = frame.frame([&] {
            (void) colour_swatch("tint", tint, hdr, bounds);
        });
        // An HDR swatch shows the colour at its hue: divided by its intensity, 2 (each channel clamped would show
        // (255, 128, 64), another hue).
        const ImDrawList &swatchList = kit_test::window_draw_list(window);
        CHECK(kit_test::near(kit_test::vertex_bounds(swatchList, theme_colour{255, 64, 32, 255}), bounds));
        CHECK(kit_test::count_vertices(swatchList, theme_colour{255, 128, 64, 255}) == 0);
        click_at(frame, bounds.centre(), draw);
        REQUIRE(ImGui::GetCurrentContext()->OpenPopupStack.Size == 1);
        // The three channels share the full picker width. HDR has no hex field.
        CHECK(frame.kit().record().find("##hex") == nullptr);
        const record_item *channels = frame.kit().record().find("channels");
        REQUIRE(channels != nullptr);
        CHECK(frame.kit().record().text_of(*channels).empty());
        CHECK(frame.kit().record().count(widget_kind::NUMBER_FIELD) == 3);
        CHECK(channels->bounds.width() == 63.0f * 4.0f + 3.0f * 4.0f);
        CHECK(frame.kit().record().text_of(recorded(frame, "##x")) == "2");
        // A value brighter than white stays.
        enter_text(recorded(frame, "##y").id, "3.5", draw);
        CHECK(tint[1] == 3.5f);
        CHECK(log.committed == 1);

        // Another count asserts and draws nothing.
        conjure::testing::expect_assert asserts = {};
        std::array<f32, 2> two = {};
        (void) frame.frame([&] {
            CHECK(colour_swatch("two", two) == edit_result{});
        });
        CHECK(asserts.count() == 1);
        CHECK(frame.kit().record().find("two") == nullptr);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("colour_swatch - read-only, mixed or disabled it opens nothing, mixed a sunken box with the dash") {
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        theme_colour value = {0xff, 0xe2, 0xb8, 0xff};
        field_mark_flags marks = field_mark_flags::READ_ONLY;
        bool disabled = false;
        const rect bounds = rect::at(math::vec2(106.0f, 60.0f), math::vec2(198.0f, 22.0f));
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                const disabled_scope off(disabled);
                (void) colour_swatch("colour", value, {.marks = marks}, bounds);
            });
        };
        frame.set_mouse(math::vec2(600.0f, 500.0f), false);
        draw();
        const ImGuiContext &context = *ImGui::GetCurrentContext();
        click_at(frame, bounds.centre(), draw);
        CHECK(context.OpenPopupStack.Size == 0);
        marks = field_mark_flags::MIXED;
        click_at(frame, bounds.centre(), draw);
        CHECK(context.OpenPopupStack.Size == 0);
        frame.set_mouse(math::vec2(600.0f, 500.0f), false);
        draw();
        const ImGuiWindow *window = frame.frame([&] {
            (void) colour_swatch("colour", value, {.marks = marks}, bounds);
        });
        const ImDrawList &drawList = kit_test::window_draw_list(window);
        CHECK(kit_test::count_vertices(drawList, value) == 0);
        CHECK(kit_test::near(kit_test::vertex_bounds(drawList, colour_of(frame, colour_token::SUNKEN)), bounds));
        CHECK(kit_test::vertex_bounds(drawList, colour_of(frame, colour_token::FAINT)) ==
          rect{math::vec2(112.0f, 71.0f), math::vec2(122.0f, 72.0f)});
        CHECK(recorded(frame, "colour").fill == colour_token::SUNKEN);
        marks = field_mark_flags::NONE;
        disabled = true;
        click_at(frame, bounds.centre(), draw);
        CHECK(context.OpenPopupStack.Size == 0);
        disabled = false;
        click_at(frame, bounds.centre(), draw);
        CHECK(context.OpenPopupStack.Size == 1);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("fields - phase 3's fields: zero canary vertices and stock items in every built-in theme at 100 and 150 "
      "% [kit_conformance]") {
        kit_test::kit_test_frame frame(math::vec2(800.0f, 600.0f));
        frame.kit().set_canary_enabled(true);
        constexpr std::array<std::string_view, 3> SPACES = {"Local", "World", "Screen"};
        usize space = 1;
        std::array<f32, 3> euler = {0.0f, 90.0f, -45.0f};
        std::array<f32, 4> tint = {1.0f, 0.5f, 0.25f, 1.0f};
        u64 count = 7;
        std::string guid = "abc";
        std::string mixedText = "mixed";
        const std::function<void()> body = [&] {
            const stock_canary_scope canary;
            (void) enum_field("space", space, {.names = SPACES, .marks = field_mark_flags::PERSISTED},
              rect::at(math::vec2(10.0f, 10.0f), math::vec2(198.0f, 22.0f)));
            (void) angle_field("rotation", euler, {}, rect::at(math::vec2(10.0f, 40.0f), math::vec2(198.0f, 22.0f)));
            (void) colour_swatch("tint", tint, {}, rect::at(math::vec2(10.0f, 70.0f), math::vec2(198.0f, 22.0f)));
            (void) number_field("count", count, {}, rect::at(math::vec2(10.0f, 100.0f), math::vec2(198.0f, 22.0f)));
            (void) reference_field("target", guid, {.icon = "entity.camera", .display = "Camera"},
              rect::at(math::vec2(10.0f, 130.0f), math::vec2(198.0f, 22.0f)));
            (void) text_field("mixed", mixedText, {.marks = field_mark_flags::MIXED},
              rect::at(math::vec2(10.0f, 160.0f), math::vec2(198.0f, 22.0f)));
            const disabled_scope off(true);
            const rect offArea = rect::at(math::vec2(10.0f, 190.0f), math::vec2(198.0f, 22.0f));
            (void) enum_field("off", space, {.names = SPACES}, offArea);
        };
        frame.set_mouse(math::vec2(700.0f, 500.0f), false);
        (void) frame.frame(body);
        kit_test::kit_probe_scope probe;
        for (const f32 scale : {1.0f, 1.5f}) {
            for (const std::string_view name : kit_test::builtin_theme_names()) {
                CAPTURE(name);
                CAPTURE(scale);
                frame.kit().apply_theme(kit_test::builtin(name), scale);
                (void) frame.frame(body);
                probe.reset();
                (void) frame.frame(body);
                CHECK(frame.last_canary().vertices == 0);
                CHECK(probe.stock_items() == 0);
            }
        }
        // With the enum's list and the swatch's popup open.
        frame.kit().apply_theme(kit_test::builtin("Midnight"), 1.0f);
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        const std::function<void()> draw = [&] {
            (void) frame.frame(body);
        };
        draw();
        click_at(frame, recorded(frame, "space").bounds.centre(), draw);
        probe.reset();
        draw();
        CHECK(ImGui::GetCurrentContext()->OpenPopupStack.Size == 1);
        CHECK(probe.stock_items() == 0);
        CHECK(kit_test::canary_vertices() == 0);
        tap(ImGuiKey_Escape, draw);
        CHECK(ImGui::GetCurrentContext()->OpenPopupStack.Size == 0);
        click_at(frame, recorded(frame, "tint").bounds.centre(), draw);
        probe.reset();
        (void) frame.frame(body);
        CHECK(ImGui::GetCurrentContext()->OpenPopupStack.Size == 1);
        CHECK(probe.stock_items() == 0);
        CHECK(kit_test::canary_vertices() == 0);
    }

    TEST_CASE("fields - steady frames of phase 3's fields allocate nothing") {
        kit_test::kit_test_frame frame;
        constexpr std::array<std::string_view, 3> SPACES = {"Local", "World", "Screen"};
        usize space = 1;
        std::array<f32, 3> euler = {0.0f, 90.0f, -45.0f};
        std::array<f32, 4> tint = {1.0f, 0.5f, 0.25f, 1.0f};
        u64 count = 7;
        std::string guid = "3c1f9e07-52d4-5b1e-8f0a-0123456789ab";
        const std::function<void()> body = [&] {
            (void) enum_field("space", space, {.names = SPACES});
            (void) angle_field("rotation", euler);
            (void) colour_swatch("tint", tint);
            (void) number_field("count", count);
            (void) reference_field("target", guid, {.icon = "entity.camera", .display = "Camera"});
            (void) vector_field("mixed", tint, {.mixed = 0b0011});
        };
        for (i32 warm = 0; warm < 3; ++warm) {
            (void) frame.frame(body);
        }
        CONJURE_CHECK_NO_ALLOCATIONS((void) frame.frame(body));
    }

    TEST_CASE("regression - phase3a props-1 a mixed enum field commits the selected row chosen, setting them all") {
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        constexpr std::array<std::string_view, 2> BODIES = {"Static", "Dynamic"};
        usize body = 0;
        field_mark_flags marks = field_mark_flags::MIXED;
        edit_log log = {};
        const rect bounds = rect::at(math::vec2(106.0f, 60.0f), math::vec2(198.0f, 22.0f));
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                log.add(enum_field("body", body, {.names = BODIES, .marks = marks}, bounds));
            });
        };
        const auto choose = [&](std::string_view name) {
            click_at(frame, bounds.centre(), draw);
            const record_item *row = nullptr;
            for (const record_item &item : frame.kit().record().items()) {
                if (item.kind == widget_kind::LIST_ROW && frame.kit().record().text_of(item) == name) {
                    row = &item;
                }
            }
            REQUIRE(row != nullptr);
            click_at(frame, row->bounds.centre(), draw);
        };
        frame.set_mouse(math::vec2(600.0f, 500.0f), false);
        draw();
        // The primary is Static and the others differ: choosing Static makes them all Static, one transaction.
        choose("Static");
        CHECK(body == 0);
        CHECK(log == edit_log{.started = 1, .committed = 1});
        // Without MIXED the same choice changes and reports nothing.
        marks = field_mark_flags::NONE;
        wait(draw);
        choose("Static");
        CHECK(log.committed == 1);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("regression - phase3a props-7 an enum's list opens on its value: selected, in view, the keyboard on it") {
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        std::vector<std::string> texts = {};
        for (i32 index = 0; index < 30; ++index) {
            texts.push_back("Layer " + std::to_string(index));
        }
        std::vector<std::string_view> names = {};
        for (const std::string &text : texts) {
            names.push_back(text);
        }
        usize layer = 20;
        edit_log log = {};
        const rect bounds = rect::at(math::vec2(106.0f, 60.0f), math::vec2(198.0f, 22.0f));
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                log.add(enum_field("layer", layer, {.names = names}, bounds));
            });
        };
        const auto row_with = [&](std::string_view name) -> const record_item * {
            for (const record_item &item : frame.kit().record().items()) {
                if (item.kind == widget_kind::LIST_ROW && frame.kit().record().text_of(item) == name) {
                    return &item;
                }
            }
            return nullptr;
        };
        frame.set_mouse(math::vec2(600.0f, 500.0f), false);
        draw();
        click_at(frame, bounds.centre(), draw);
        draw();
        REQUIRE(ImGui::GetCurrentContext()->OpenPopupStack.Size == 1);
        // Layer 20, past the 12 rows shown, is in view, drawn selected, and has the keyboard.
        const record_item *current = row_with("Layer 20");
        REQUIRE(current != nullptr);
        CHECK(current->fill == colour_token::ACCENT_SOFT);
        CHECK(current->text == colour_token::ACCENT_TEXT);
        CHECK(current->has(item_state_flags::VISIBLE));
        CHECK(ImGui::GetCurrentContext()->NavId == current->id);
        const record_item *other = row_with("Layer 19");
        REQUIRE(other != nullptr);
        CHECK(other->fill == colour_token::CLEAR);
        CHECK(other->text == colour_token::BODY_TEXT);
        CHECK(row_with("Layer 0") == nullptr);
        // Enter at once chooses the value it has: nothing changes.
        tap(ImGuiKey_Enter, draw);
        CHECK(layer == 20);
        CHECK(log.committed == 0);
        CHECK(ImGui::GetCurrentContext()->OpenPopupStack.Size == 0);
        // Down then Enter chooses the next one.
        click_at(frame, bounds.centre(), draw);
        draw();
        tap(ImGuiKey_DownArrow, draw);
        tap(ImGuiKey_Enter, draw);
        CHECK(layer == 21);
        CHECK(log.committed == 1);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("regression - phase3a props-9 an 8-bit swatch's channel is written live while dragged, Escape restores") {
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        const theme_colour start = {0x40, 0x80, 0xc0, 0xff};
        theme_colour value = start;
        edit_log log = {};
        const rect bounds = rect::at(math::vec2(106.0f, 60.0f), math::vec2(198.0f, 22.0f));
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                log.add(colour_swatch("colour", value, {}, bounds));
            });
        };
        frame.set_mouse(math::vec2(600.0f, 500.0f), false);
        draw();
        click_at(frame, bounds.centre(), draw);
        REQUIRE(ImGui::GetCurrentContext()->OpenPopupStack.Size == 1);
        const record_item *red = frame.kit().record().find("##x");
        REQUIRE(red != nullptr);
        const math::vec2 at = red->bounds.centre();
        press(frame, at, draw);
        frame.set_mouse(at + math::vec2(20.0f, 0.0f), true);
        draw();
        const u8 first = value.r;
        CHECK(first > start.r);
        CHECK(log.started == 1);
        frame.set_mouse(at + math::vec2(40.0f, 0.0f), true);
        draw();
        CHECK(value.r > first);
        CHECK(value.g == start.g);
        CHECK(value.b == start.b);
        // Escape while dragging puts the colour the drag started from back.
        kit_test::key(ImGuiKey_Escape, true);
        draw();
        kit_test::key(ImGuiKey_Escape, false);
        release(frame, at + math::vec2(40.0f, 0.0f), draw);
        CHECK(value == start);
        CHECK(log.committed == 0);
        frame.kit().set_metrics(nullptr);
    }

    /*-----------------------------------------------------------------------*/
    // Phase 3b: a read-only swatch, a live filter

    TEST_CASE("colour_swatch - read-only, its value is a chip inside a clear frame, apart from an editable swatch") {
        // The v8 images: a read-only swatch was drawn as an editable one (the same value to its edge, the same edge),
        // so nothing said it would not open. As a read-only field drops its sunken well, it shows its value as a chip
        // READ_ONLY_SWATCH_INSET inside its frame.
        kit_test::kit_test_frame frame;
        const theme_colour value = {0x33, 0xb2, 0x66, 0xff};
        const rect editable = rect::at(math::vec2(106.0f, 60.0f), math::vec2(198.0f, 22.0f));
        const rect readOnly = rect::at(math::vec2(106.0f, 100.0f), math::vec2(198.0f, 22.0f));
        frame.set_mouse(math::vec2(700.0f, 500.0f), false);
        for (const std::string_view theme : {"Midnight", "High contrast"}) {
            CAPTURE(theme);
            frame.kit().apply_theme(kit_test::builtin(theme));
            theme_colour shown = value;
            theme_colour locked = value;
            const ImGuiWindow *window = frame.frame([&] {
                (void) colour_swatch("editable", shown, {}, editable);
                (void) colour_swatch("locked", locked, {.marks = field_mark_flags::READ_ONLY}, readOnly);
            });
            const ImDrawList &drawList = kit_test::window_draw_list(window);
            // The editable swatch fills to its edge; the read-only one READ_ONLY_SWATCH_INSET inside it on every side.
            const auto value_bounds = [&](const rect &area) {
                rect bounds = {};
                bool first = true;
                for (const ImDrawVert &vertex : drawList.VtxBuffer) {
                    const math::vec2 at(vertex.pos.x, vertex.pos.y);
                    if (vertex.col != IM_COL32(value.r, value.g, value.b, value.a) || !area.inset(-1.0f).contains(at)) {
                        continue;
                    }
                    bounds = first ? rect{at, at} : rect{
                      math::vec2(std::min(bounds.min.x, at.x), std::min(bounds.min.y, at.y)),
                      math::vec2(std::max(bounds.max.x, at.x), std::max(bounds.max.y, at.y)),
                    };
                    first = false;
                }
                return bounds;
            };
            CHECK(kit_test::near(value_bounds(editable), editable));
            const f32 inset = READ_ONLY_SWATCH_INSET;
            CHECK(kit_test::near(value_bounds(readOnly), readOnly.inset(inset, inset)));
            // Its frame is clear (no fill under the chip), its edge the field's; it records no fill.
            CHECK(recorded(frame, "locked").fill == colour_token::CLEAR);
            CHECK(recorded(frame, "locked").line == colour_token::CONTROL_LINE);
            // And it never opens.
            ImGui::ActivateItemByID(recorded(frame, "locked").id);
            (void) frame.frame([&] {
                (void) colour_swatch("locked", locked, {.marks = field_mark_flags::READ_ONLY}, readOnly);
            });
            (void) frame.frame([&] {
                (void) colour_swatch("locked", locked, {.marks = field_mark_flags::READ_ONLY}, readOnly);
            });
            CHECK(ImGui::GetCurrentContext()->OpenPopupStack.Size == 0);
        }
        // Too narrow for the chip: no value, no fault.
        theme_colour tiny = value;
        const rect sliver = rect::at(math::vec2(106.0f, 140.0f), math::vec2(4.0f, 22.0f));
        const ImGuiWindow *narrow = frame.frame([&] {
            (void) colour_swatch("tiny", tiny, {.marks = field_mark_flags::READ_ONLY}, sliver);
        });
        CHECK(kit_test::count_vertices(kit_test::window_draw_list(narrow), value) == 0);
    }

    TEST_CASE("search_field and text_field - live, the value follows the edit as it is typed, Escape puts it back") {
        kit_test::kit_test_frame frame;
        std::string filter = {};
        std::string committed = {};
        edit_log log = {};
        bool takeFocus = true;
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                const search_field_props props = {.placeholder = "Filter", .takeFocus = takeFocus, .live = true};
                log.add(search_field("filter", filter, props));
                takeFocus = false;
                (void) text_field("plain", committed);
            });
        };
        draw();
        draw();
        // takeFocus started the edit: typing goes in at once and the value takes each change.
        kit_test::type_text("spr");
        draw();
        CHECK(filter == "spr");
        CHECK(log.changed > 0);
        CHECK(log.committed == 0);
        kit_test::type_text("i");
        draw();
        CHECK(filter == "spri");
        // Escape ends the edit and puts back the text from before it, reported as a change, as ImGui's own field did:
        // a filter typed into goes back to what it was.
        const u32 changesBeforeEscape = log.changed;
        tap(ImGuiKey_Escape, draw);
        draw();
        CHECK(filter.empty());
        CHECK(log.changed > changesBeforeEscape);
        CHECK(log.committed == 0);
        CHECK(active_id() == 0);
        // From a text the edit started with, Escape goes back to that text.
        filter = "spr";
        enter_on(recorded(frame, "##filter").id);
        draw();
        draw();
        kit_test::type_text("x");
        draw();
        CHECK(filter == "x");
        tap(ImGuiKey_Escape, draw);
        draw();
        CHECK(filter == "spr");
        // Enter keeps what was typed.
        enter_on(recorded(frame, "##filter").id);
        draw();
        draw();
        kit_test::type_text("cam");
        draw();
        tap(ImGuiKey_Enter, draw);
        draw();
        CHECK(filter == "cam");
        CHECK(active_id() == 0);
        // A text field that is not live changes only on a commit.
        enter_on(recorded(frame, "##plain").id);
        draw();
        draw();
        kit_test::type_text("abc");
        draw();
        CHECK(committed.empty());
        tap(ImGuiKey_Enter, draw);
        CHECK(committed == "abc");
        // A live read-only field changes nothing.
        std::string locked = "fixed";
        const std::function<void()> lockedDraw = [&] {
            (void) frame.frame([&] {
                const text_field_props props = {.marks = field_mark_flags::READ_ONLY, .live = true};
                (void) text_field("locked", locked, props);
            });
        };
        lockedDraw();
        enter_on(recorded(frame, "##locked").id);
        lockedDraw();
        lockedDraw();
        kit_test::type_text("x");
        lockedDraw();
        tap(ImGuiKey_Enter, lockedDraw);
        CHECK(locked == "fixed");
    }
}

/*---------------------------------------------------------------------------*/
// Phase 4a: rect tags, the swatch's colour picker, the code ligatures in an edit

TEST_SUITE("editor/kit/fields") {
    TEST_CASE("vector_field - RECT tags X Y W H: the corner on its axes' colours, the size muted (a UV rect)") {
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        std::array<f32, 4> uv = {0.0f, 0.0f, 0.5f, 0.25f};
        const rect bounds = rect::at(math::vec2(106.0f, 60.0f), math::vec2(266.0f, 22.0f));
        const ImGuiWindow *window = frame.frame([&] {
            (void) vector_field("uv", uv, {.tags = vector_tags::RECT}, bounds);
        });
        CHECK(frame.kit().record().text_of(recorded(frame, "uv")) == "X Y W H");
        const row_arrangement placed = arrange_vector(4, bounds, frame.kit().tokens());
        const ImDrawList &list = kit_test::window_draw_list(window);
        const auto tag_of = [&](usize index) {
            const slot_box box = placed.box(index * 2);
            return rect{math::vec2(box.start, bounds.min.y), math::vec2(box.end(), bounds.max.y)};
        };
        CHECK(colour_in(list, colour_of(frame, colour_token::AXIS_X), tag_of(0)) > 0);
        CHECK(colour_in(list, colour_of(frame, colour_token::AXIS_Y), tag_of(1)) > 0);
        CHECK(colour_in(list, colour_of(frame, colour_token::MUTED), tag_of(2)) > 0);
        CHECK(colour_in(list, colour_of(frame, colour_token::MUTED), tag_of(3)) > 0);
        // No Z: the third tag is a size, never the Z axis's blue.
        CHECK(colour_in(list, colour_of(frame, colour_token::AXIS_Z), bounds) == 0);
        // Each component edits its own value.
        enter_text(recorded(frame, "##w").id, "0.75", [&] {
            (void) frame.frame([&] {
                (void) vector_field("uv", uv, {.tags = vector_tags::RECT}, bounds);
            });
        });
        CHECK(uv == std::array<f32, 4>{0.0f, 0.0f, 0.5f, 0.75f});
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("colour_swatch - its picker opens on the value as its before chip, a click outside keeps the edit") {
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        theme_colour value = {0x40, 0x80, 0xc0, 0xff};
        edit_log log = {};
        const rect bounds = rect::at(math::vec2(106.0f, 60.0f), math::vec2(198.0f, 22.0f));
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                log.add(colour_swatch("colour", value, {}, bounds));
            });
        };
        frame.set_mouse(math::vec2(700.0f, 580.0f), false);
        draw();
        click_at(frame, bounds.centre(), draw);
        const ImGuiContext &context = *ImGui::GetCurrentContext();
        REQUIRE(context.OpenPopupStack.Size == 1);
        CHECK(recorded(frame, "colour").kind == widget_kind::COLOUR_SWATCH);
        const record_item *picker = nullptr;
        for (const record_item &item : frame.kit().record().items()) {
            if (item.kind == widget_kind::COLOUR_PICKER) {
                picker = &item;
            }
        }
        REQUIRE(picker != nullptr);
        CHECK(picker->bounds.min.y >= bounds.max.y);
        // The before chip shows the colour the popup opened on, a press puts it back.
        const rect before = recorded(frame, "before").bounds;
        enter_text(recorded(frame, "##hex").id, "#112233", draw);
        CHECK(value == theme_colour{0x11, 0x22, 0x33, 0xff});
        click_at(frame, before.centre(), draw);
        CHECK(value == theme_colour{0x40, 0x80, 0xc0, 0xff});
        CHECK(log.committed == 2);
        // A drag on the area writes live; a click outside closes the popup and keeps the colour.
        const rect area = recorded(frame, "area").bounds;
        click_at(frame, math::vec2(area.min.x + 10.0f, area.min.y + 10.0f), draw);
        const theme_colour picked = value;
        CHECK(picked != theme_colour{0x40, 0x80, 0xc0, 0xff});
        click_at(frame, math::vec2(700.0f, 580.0f), draw);
        CHECK(context.OpenPopupStack.Size == 0);
        CHECK(value == picked);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("colour_swatch - Escape closes its picker and puts back the colour it opened on, one edit") {
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        theme_colour value = {0x40, 0x80, 0xc0, 0xff};
        std::array<f32, 4> floats = {2.0f, 0.5f, 0.25f, 1.0f};
        bool useFloats = false;
        edit_log log = {};
        const rect bounds = rect::at(math::vec2(106.0f, 60.0f), math::vec2(198.0f, 22.0f));
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                if (useFloats) {
                    log.add(colour_swatch("glow", std::span<f32>(floats), {.hdr = true}, bounds));
                } else {
                    log.add(colour_swatch("colour", value, {}, bounds));
                }
            });
        };
        frame.set_mouse(math::vec2(700.0f, 580.0f), false);
        draw();
        click_at(frame, bounds.centre(), draw);
        REQUIRE(ImGui::GetCurrentContext()->OpenPopupStack.Size == 1);
        const rect area = recorded(frame, "area").bounds;
        click_at(frame, math::vec2(area.min.x + 10.0f, area.min.y + 10.0f), draw);
        CHECK(value != theme_colour{0x40, 0x80, 0xc0, 0xff});
        const edit_log beforeEscape = log;
        frame.set_mouse(math::vec2(700.0f, 580.0f), false);
        draw();
        tap(ImGuiKey_Escape, draw);
        CHECK(ImGui::GetCurrentContext()->OpenPopupStack.Size == 0);
        CHECK(value == theme_colour{0x40, 0x80, 0xc0, 0xff});
        CHECK(log.started == beforeEscape.started + 1);
        CHECK(log.committed == beforeEscape.committed + 1);
        // Opened and closed with Escape untouched: nothing to put back, no edit.
        click_at(frame, bounds.centre(), draw);
        frame.set_mouse(math::vec2(700.0f, 580.0f), false);
        draw();
        const edit_log untouched = log;
        tap(ImGuiKey_Escape, draw);
        CHECK(ImGui::GetCurrentContext()->OpenPopupStack.Size == 0);
        CHECK(log.started == untouched.started);
        // Float channels too, HDR values back exactly.
        useFloats = true;
        draw();
        click_at(frame, bounds.centre(), draw);
        REQUIRE(ImGui::GetCurrentContext()->OpenPopupStack.Size == 1);
        enter_text(recorded(frame, "##x").id, "4", draw);
        CHECK(floats[0] == 4.0f);
        frame.set_mouse(math::vec2(700.0f, 580.0f), false);
        draw();
        tap(ImGuiKey_Escape, draw);
        CHECK(floats == std::array<f32, 4>{2.0f, 0.5f, 0.25f, 1.0f});
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("text_field - a code field edits with its ligatures, the run that holds the caret in plain characters") {
        kit_test::kit_test_frame frame;
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        const theme &midnight = kit_test::builtin("Midnight");
        const std::array<std::filesystem::path, 1> folders = {editor_test::bundled_font_folder()};
        CONJURE_REQUIRE_OK(frame.kit().type().try_rebuild(midnight, 1.0f, folders));
        const typography &type = frame.kit().type();
        REQUIRE(type.shapes(type_role::MONO));
        std::string value = "a != b";
        const rect bounds = rect::at(math::vec2(100.0f, 60.0f), math::vec2(200.0f, 22.0f));
        const ImGuiWindow *window = nullptr;
        const std::function<void()> draw = [&] {
            window = frame.frame([&] {
                (void) text_field("code", value, {.role = type_role::MONO}, bounds);
            });
        };
        draw();
        const theme_colour strong = colour_of(frame, colour_token::STRONG);
        // The quads of the text drawn in the field's colour, and the texture coordinates of each.
        const auto glyph_uvs = [&] {
            std::vector<ImVec2> uvs = {};
            const ImDrawList &list = kit_test::window_draw_list(window);
            for (int index = 0; index + 3 < list.VtxBuffer.Size; ++index) {
                const ImDrawVert &corner = list.VtxBuffer[index];
                if (corner.col == IM_COL32(strong.r, strong.g, strong.b, strong.a) &&
                    list.VtxBuffer[index + 2].uv.x != corner.uv.x) {
                    uvs.push_back(corner.uv);
                    index += 3;
                }
            }
            return uvs;
        };
        // The caret blinks (ImGui's rule, which the kit's caret keeps): the frames until it is hidden, so only the
        // glyphs are counted. An input shows it for 0.8 s from -0.3 s; at 1/60 s a frame, 70 frames lie in its gap.
        ImGui::GetIO().ConfigInputTextCursorBlink = true;
        const auto settle = [&] {
            for (i32 index = 0; index < 70; ++index) {
                draw();
            }
        };
        // At rest "!=" is one ligature (a spacer cell and the joined glyph): three quads. The plain glyphs, with the
        // ligatures off: four.
        const std::vector<ImVec2> atRest = glyph_uvs();
        CHECK(atRest.size() == 3);
        frame.kit().type().set_code_ligatures(false);
        draw();
        const std::vector<ImVec2> plain = glyph_uvs();
        CHECK(plain.size() == 4);
        frame.kit().type().set_code_ligatures(true);
        draw();
        // Being edited with the caret at the end: away from "!=", which shows its ligature as at rest.
        enter_on(recorded(frame, "##code").id);
        draw();
        draw();
        CHECK(frame.kit().edits().owner() == recorded(frame, "##code").id);
        tap(ImGuiKey_End, draw);
        settle();
        const std::vector<ImVec2> edited = glyph_uvs();
        REQUIRE(edited.size() == atRest.size());
        for (usize index = 0; index < edited.size(); ++index) {
            CHECK(edited[index].x == atRest[index].x);
            CHECK(edited[index].y == atRest[index].y);
        }
        // ImGui's own text is transparent: no second copy of the glyphs.
        CHECK(glyph_uvs().size() == 3);
        // The caret right after "!=": the run that holds it is drawn plain, as the text's own characters.
        for (i32 step = 0; step < 2; ++step) {
            tap(ImGuiKey_LeftArrow, draw);
        }
        settle();
        const std::vector<ImVec2> held = glyph_uvs();
        REQUIRE(held.size() == plain.size());
        for (usize index = 0; index < held.size(); ++index) {
            CHECK(held[index].x == plain[index].x);
            CHECK(held[index].y == plain[index].y);
        }
        CHECK(std::string(type.edit_cells(type_role::MONO, "a != b", 4)) == "a != b");
        // Typing "=": the run grows under the caret and stays plain; moved away it joins.
        kit_test::type_text("=");
        draw();
        CHECK(frame.kit().edits().buffer() == "a !== b");
        CHECK(std::string(type.edit_cells(type_role::MONO, "a !== b", 5)) == "a !== b");
        CHECK(std::string(type.edit_cells(type_role::MONO, "a !== b", 7)) == std::string(type.cells(type_role::MONO,
          "a !== b")));
        tap(ImGuiKey_Escape, draw);
        CHECK(value == "a != b");
    }

    TEST_CASE("text_field - an edited text shows new characters, and accents on their letters, in the same frame") {
        kit_test::kit_test_frame frame;
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        const theme &midnight = kit_test::builtin("Midnight");
        const std::array<std::filesystem::path, 1> folders = {editor_test::bundled_font_folder()};
        CONJURE_REQUIRE_OK(frame.kit().type().try_rebuild(midnight, 1.0f, folders));
        const typography &type = frame.kit().type();
        std::string value = "start";
        type_role role = type_role::BODY;
        SUBCASE("a role ImGui draws the edit of") {
            role = type_role::BODY;
        }
        SUBCASE("a code role") {
            role = type_role::MONO;
        }
        REQUIRE(type.shapes(role) == (role == type_role::MONO));
        const rect bounds = rect::at(math::vec2(100.0f, 60.0f), math::vec2(300.0f, 22.0f));
        const ImGuiWindow *window = nullptr;
        const std::function<void()> draw = [&] {
            window = frame.frame([&] { (void) text_field("name", value, {.role = role}, bounds); });
        };
        draw();
        const theme_colour strong = colour_of(frame, colour_token::STRONG);
        const auto glyph_uvs = [&] {
            std::vector<ImVec2> uvs = {};
            const ImDrawList &list = kit_test::window_draw_list(window);
            for (int index = 0; index + 3 < list.VtxBuffer.Size; ++index) {
                const ImDrawVert &corner = list.VtxBuffer[index];
                if (corner.col == IM_COL32(strong.r, strong.g, strong.b, strong.a) &&
                    list.VtxBuffer[index + 2].uv.x != corner.uv.x) {
                    // The far corner: the field cuts the empty edge of its first letter off at the near one.
                    uvs.push_back(list.VtxBuffer[index + 2].uv);
                    index += 3;
                }
            }
            return uvs;
        };
        const auto shows = [&](const std::vector<ImVec2> &uvs, char32_t character) {
            const ImFontGlyph *glyph = type.font(role)->FindGlyphNoFallback(static_cast<ImWchar>(character));
            return glyph != nullptr && std::any_of(uvs.begin(), uvs.end(), [glyph](const ImVec2 &uv) {
                return uv.x == glyph->U1 && uv.y == glyph->V1;
            });
        };
        const auto shows_missing = [&](const std::vector<ImVec2> &uvs) {
            const ImFontGlyph *missing = type.font(role)->FallbackGlyph;
            return std::any_of(uvs.begin(), uvs.end(), [missing](const ImVec2 &uv) {
                return uv.x == missing->U1 && uv.y == missing->V1;
            });
        };
        enter_on(recorded(frame, "##name").id);
        draw();
        draw();
        REQUIRE(frame.kit().edits().owner() == recorded(frame, "##name").id);

        // Typed over the selection: the very frame that takes the characters shows them.
        kit_test::type_text("\u0141\u1EBF");
        draw();
        REQUIRE(frame.kit().edits().buffer() == "\u0141\u1EBF");
        std::vector<ImVec2> uvs = glyph_uvs();
        CHECK(uvs.size() == 2);
        CHECK(shows(uvs, 0x0141));
        CHECK(shows(uvs, 0x1EBF));
        CHECK_FALSE(shows_missing(uvs));

        // An accent apart from its letter: the composed letter, in that frame and in the next ones.
        kit_test::type_text("e\u0301x");
        for (i32 index = 0; index < 2; ++index) {
            CAPTURE(index);
            draw();
            uvs = glyph_uvs();
            CHECK(uvs.size() == 4);
            CHECK(shows(uvs, 0x00E9));
            CHECK(shows(uvs, U'x'));
            CHECK_FALSE(shows(uvs, U'e'));
            CHECK_FALSE(shows_missing(uvs));
        }
        // The text keeps its own characters, and Backspace takes the accent alone.
        CHECK(frame.kit().edits().buffer() == "\u0141\u1EBFe\u0301x");
        tap(ImGuiKey_LeftArrow, draw);
        tap(ImGuiKey_Backspace, draw);
        CHECK(frame.kit().edits().buffer() == "\u0141\u1EBFex");
        uvs = glyph_uvs();
        CHECK(shows(uvs, U'e'));
        CHECK_FALSE(shows(uvs, 0x00E9));
        // The style is as before: the next text field's colour is not the transparent one.
        CHECK(ImGui::GetStyle().Colors[ImGuiCol_Text].w > 0.0f);
        tap(ImGuiKey_Escape, draw);
        CHECK(value == "start");
    }

    TEST_CASE("regression - phase4a widgets-3 a swatch's colour drags onto another, its menu copies and pastes hex") {
        kit_test::kit_test_frame frame;
        capture_clipboard();
        theme_colour first = {0x10, 0x20, 0x30, 0xff};
        theme_colour second = {0x40, 0x50, 0x60, 0x80};
        theme_colour locked = {0x01, 0x02, 0x03, 0xff};
        std::array<f32, 4> tint = {0.25f, 0.5f, 1.5f, 1.0f};
        edit_log firstLog = {};
        edit_log secondLog = {};
        edit_log lockedLog = {};
        edit_log tintLog = {};
        const rect firstBounds = rect::at(math::vec2(20.0f, 20.0f), math::vec2(100.0f, 22.0f));
        const rect secondBounds = rect::at(math::vec2(20.0f, 100.0f), math::vec2(100.0f, 22.0f));
        const rect lockedBounds = rect::at(math::vec2(20.0f, 180.0f), math::vec2(100.0f, 22.0f));
        const rect tintBounds = rect::at(math::vec2(20.0f, 260.0f), math::vec2(100.0f, 22.0f));
        const ImGuiWindow *window = nullptr;
        const std::function<void()> draw = [&] {
            window = frame.frame([&] {
                firstLog.add(colour_swatch("first", first, {}, firstBounds));
                secondLog.add(colour_swatch("second", second, {}, secondBounds));
                lockedLog.add(colour_swatch("locked", locked, {.marks = field_mark_flags::READ_ONLY}, lockedBounds));
                tintLog.add(colour_swatch("tint", tint, {}, tintBounds));
            });
        };
        // Press on one swatch, drag past ImGui's threshold, carry it to another and let go there.
        const auto carry = [&](const rect &from, const rect &to) {
            frame.set_mouse(from.centre(), false);
            draw();
            draw();
            frame.set_mouse(from.centre(), true);
            draw();
            frame.set_mouse(from.centre() + math::vec2(0.0f, 30.0f), true);
            draw();
            frame.set_mouse(to.centre(), true);
            draw();
            draw();
        };
        const auto drop = [&](const rect &to) {
            frame.set_mouse(to.centre(), false);
            draw();
            draw();
        };
        draw();
        const theme_colour accent = frame.kit().tokens().colour(colour_token::ACCENT);
        // Accent vertices on a swatch's edge (the held source draws its own accent edge elsewhere).
        const auto accent_inside = [&](const rect &bounds) {
            usize found = 0;
            for (const ImDrawVert &vertex : kit_test::window_draw_list(window).VtxBuffer) {
                const bool on = vertex.pos.x >= bounds.min.x - 1.0f && vertex.pos.x <= bounds.max.x + 1.0f &&
                  vertex.pos.y >= bounds.min.y - 1.0f && vertex.pos.y <= bounds.max.y + 1.0f;
                found += on && vertex.col == IM_COL32(accent.r, accent.g, accent.b, accent.a) ? 1 : 0;
            }
            return found > 0;
        };

        // The first onto the second: the payload is the kit's colour, the accent edge shows on the target while it
        // hovers, and the drop writes it whole (the second's alpha too) as one edit; neither opens its picker.
        CHECK_FALSE(accent_inside(secondBounds));
        carry(firstBounds, secondBounds);
        const ImGuiPayload *payload = ImGui::GetDragDropPayload();
        REQUIRE(payload != nullptr);
        CHECK(payload->IsDataType(std::string(COLOUR_DRAG_PAYLOAD).c_str()));
        CHECK(accent_inside(secondBounds));
        drop(secondBounds);
        CHECK(second == theme_colour{0x10, 0x20, 0x30, 0xff});
        CHECK(first == theme_colour{0x10, 0x20, 0x30, 0xff});
        CHECK(secondLog.started == 1);
        CHECK(secondLog.committed == 1);
        CHECK(firstLog.started == 0);
        CHECK(ImGui::GetCurrentContext()->OpenPopupStack.Size == 0);

        // A read-only swatch takes no colour.
        carry(firstBounds, lockedBounds);
        drop(lockedBounds);
        CHECK(locked == theme_colour{0x01, 0x02, 0x03, 0xff});
        CHECK(lockedLog.started == 0);

        // A float colour past 1 onto an 8-bit swatch: divided by its intensity there, so it keeps its hue (each
        // channel clamped, it was #4080ff, a bluer colour than the one dropped).
        carry(tintBounds, secondBounds);
        drop(secondBounds);
        CHECK(second == theme_colour{0x2b, 0x55, 0xff, 0xff});
        CHECK(secondLog.committed == 2);

        // The menu: Copy hex puts the colour's hex on the clipboard.
        const auto open_menu = [&](const rect &bounds) {
            frame.set_mouse(bounds.centre(), false);
            draw();
            ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, true);
            draw();
            ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, false);
            draw();
            draw();
        };
        const auto choose = [&](std::string_view key) {
            const record_item *item = frame.kit().record().find(key);
            REQUIRE_MESSAGE(item != nullptr, key);
            const bool enabled = !item->has(item_state_flags::DISABLED);
            ImGui::ActivateItemByID(item->id);
            draw();
            draw();
            return enabled;
        };
        open_menu(firstBounds);
        CHECK(choose(COPY_HEX_ITEM));
        CHECK(sClipboard == "#102030");
        // Paste hex writes it into the float swatch, its HDR blue replaced, as one edit.
        open_menu(tintBounds);
        CHECK(choose(PASTE_HEX_ITEM));
        CHECK(tint[0] == doctest::Approx(16.0f / 255.0f));
        CHECK(tint[1] == doctest::Approx(32.0f / 255.0f));
        CHECK(tint[2] == doctest::Approx(48.0f / 255.0f));
        CHECK(tint[3] == 1.0f);
        CHECK(tintLog.committed == 1);
        // A read-only swatch's Paste hex is disabled; so is any Paste while the clipboard holds no colour.
        open_menu(lockedBounds);
        CHECK_FALSE(choose(PASTE_HEX_ITEM));
        CHECK(locked == theme_colour{0x01, 0x02, 0x03, 0xff});
        sClipboard = "not a colour";
        open_menu(secondBounds);
        CHECK_FALSE(choose(PASTE_HEX_ITEM));
        CHECK(second == theme_colour{0x2b, 0x55, 0xff, 0xff});
        // A translucent colour copies with its alpha.
        second.a = 0x80;
        draw();
        open_menu(secondBounds);
        CHECK(choose(COPY_HEX_ITEM));
        CHECK(sClipboard == "#2b55ff80");
    }
}

// Phase 4b: a float colour's range, an HDR colour shown at its hue, the vector field's components at the inspector's
// width

TEST_SUITE("editor/kit/fields") {
    TEST_CASE("rounded_number - fractions lose decimals before the leading zero and keep their sign") {
        const fixed_text_metrics metrics;
        std::array<char, 64> buffer = {};
        const auto shown = [&](f64 value, std::string_view space) {
            return rounded_number(value, metrics.measure(type_role::MONO, space).x, metrics, buffer);
        };
        CHECK(shown(0.72198, "0.000000") == "0.722");
        CHECK(shown(0.72198, "0.00") == "0.72");
        CHECK(shown(0.72198, ".00") == ".72");
        CHECK(shown(-0.72198, "-.00") == "-.72");
        CHECK(shown(0.5, "0.000") == "0.5");
        CHECK(shown(-0.0001, "0.000") == "0");
        CHECK(shown(12.3456, "00.0") == "12.3");
    }

    TEST_CASE("vector_field - a tiny position rounds only on the face and keeps its exact hover and copy") {
        const fixed_text_metrics metrics;
        kit_test::kit_test_frame frame;
        frame.kit().set_metrics(&metrics);
        capture_clipboard();
        constexpr f32 HEIGHT = -4.7683716e-07f;
        constexpr std::string_view EXACT = "-4.7683716e-07";
        std::array<f32, 3> position = {1.0f, HEIGHT, 3.0f};
        const rect area = rect::at(math::vec2(106.0f, 40.0f), math::vec2(197.0f, 22.0f));
        u32 yId = 0;
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                (void) vector_field("position", position, {}, area);
                const id_scope ids("position");
                yId = field_id("y");
            });
        };
        draw();
        const frame_record &record = frame.kit().record();
        const record_item *y = record.find_id(yId);
        REQUIRE(y != nullptr);
        CHECK(record.text_of(*y) == "0");
        frame.set_mouse(y->bounds.centre(), false);
        wait(draw);
        wait(draw);
        CHECK(recorded_text(frame, EXACT));
        enter_on(yId);
        draw();
        draw();
        REQUIRE(frame.kit().edits().buffer() == EXACT);
        const auto modifier = ImGui::GetIO().ConfigMacOSXBehaviors ? ImGuiMod_Super : ImGuiMod_Ctrl;
        kit_test::key(modifier, true);
        draw();
        tap(ImGuiKey_C, draw);
        kit_test::key(modifier, false);
        draw();
        CHECK(sClipboard == EXACT);
        tap(ImGuiKey_Escape, draw);
        CHECK(position[1] == HEIGHT);
    }

    TEST_CASE("number_field - narrow numbers lose decimals or show dots alone without a misleading prefix") {
        const fixed_text_metrics metrics;
        kit_test::kit_test_frame frame;
        frame.kit().set_metrics(&metrics);
        const auto check = [&](
          auto number,
          std::string_view cells,
          std::string_view expected,
          const number_field_props &props = {}
        ) {
            CAPTURE(cells);
            CAPTURE(expected);
            auto value = number;
            const f32 width = metrics.measure(type_role::MONO, cells).x + frame.kit().tokens().px(metric::PAD_FIELD);
            const rect area = rect::at(math::vec2(20.0f, 60.0f), math::vec2(width, 22.0f));
            (void) frame.frame([&] {
                (void) number_field("narrow", value, props, area);
            });
            CHECK(frame.kit().record().text_of(recorded(frame, "##narrow")) == expected);
            CHECK(value == number);
        };
        check(-4.7683716e-07f, "00000", "0");
        check(-4.7683716e-07f, "00000", "0 m", {.unit = "m"});
        check(-4.7683716e-07f, "000000000000000", "-4.7683716e-07");
        check(-0.0f, "0", "0");
        check(-0.0f, "00000", "0");
        check(12.345678, "0000", "12.3");
        check(12.345678, "00000", "12.35");
        check(1.5e+12, "0000000", "1.5e+12");
        check(1.5e+12, "000000", "...");
        check(1e-20, "00000", "1e-20");
        check(1e-20, "0000", "0");
        check(1e+300, "00000", "...", {.rounded = true});
        check(123456789.0, "00000000", "...", {.unit = "m", .rounded = true});
        check(i64{123456789}, "00000000", "...");
        check(i64{123456789}, "000000000", "123456789");
        check(std::numeric_limits<u64>::max(), "00000", "...");
    }

    TEST_CASE("number_field - a track held while the value grows never clips the new number") {
        track_probe<f64> probe(0.25);
        probe.press_at(110.0f);
        REQUIRE(active_id() == probe.id);
        probe.value = 123456789.0;
        probe.draw();
        CHECK(probe.count(probe.line()) > 0);
        CHECK(probe.text() == "...");
        probe.point(110.0f, false);
        probe.draw();
        CHECK(probe.count(probe.line()) == 0);
        CHECK(probe.text() == "123456789");
        CHECK(probe.value == 123456789.0);
    }

    TEST_CASE("number_field - a long number borrows half the left padding before cutting any digits") {
        kit_test::kit_test_frame frame;
        const theme &midnight = kit_test::builtin("Midnight");
        const std::array<std::filesystem::path, 1> folders = {editor_test::bundled_font_folder()};
        CONJURE_REQUIRE_OK(frame.kit().type().try_rebuild(midnight, 1.0f, folders));
        frame.kit().set_metrics(nullptr);
        const f32 width = frame.kit().metrics().measure(type_role::MONO, "-123.456").x;
        const theme_colour ink = colour_of(frame, colour_token::STRONG);
        f32 value = -123.456f;
        const auto draw = [&](f32 space) -> const ImDrawList & {
            const ImGuiWindow *window = frame.frame([&] {
                const rect bounds = rect::at(math::vec2(20.0f, 60.0f), math::vec2(space, 22.0f));
                (void) number_field("value", value, {}, bounds);
            });
            return kit_test::window_draw_list(window);
        };
        const auto &wide = draw(width + 24.0f);
        const usize vertices = kit_test::count_vertices(wide, ink);
        REQUIRE(vertices > 0);
        const f32 left = kit_test::vertex_bounds(wide, ink).min.x;
        // Seven spare pixels fit two three-pixel margins, but not six on the left and three on the right.
        const auto &tight = draw(width + 7.0f);
        CHECK(kit_test::count_vertices(tight, ink) == vertices);
        CHECK(kit_test::vertex_bounds(tight, ink).min.x == left - 3.0f);
    }

    TEST_CASE("colour_field - all five clipboard forms round trip RGB and RGBA without writing hidden alpha") {
        constexpr std::array<f32, 4> GREEN = {0.0f, 1.0f, 0.0f, 1.0f};
        struct spelling {
            std::string_view form;
            std::string_view rgb;
            std::string_view rgba;
        };
        constexpr std::array<spelling, 5> FORMS = {{
          {"rgba", "rgba(0, 1, 0)", "rgba(0, 1, 0, 1)"},
          {"rgba255", "rgba255(0, 255, 0)", "rgba255(0, 255, 0, 255)"},
          {"hsva", "hsva(120, 100, 100)", "hsva(120, 100, 100, 100)"},
          {"hex", "#00ff00", "#00ff00ff"},
          {"integer", "65280", "16711935"},
        }};
        for (const auto &item : FORMS) {
            CAPTURE(item.form);
            const auto rgb = std::span(GREEN).first(3);
            CHECK(kit::detail::colour_text(rgb, false, item.form) == item.rgb);
            CHECK(kit::detail::colour_text(GREEN, false, item.form) == item.rgba);
            std::array<f32, 4> tint = {1.0f, 0.0f, 1.0f, 0.73129f};
            REQUIRE(kit::detail::read_colour(item.rgb, std::span(tint).first(3), false));
            CHECK(std::ranges::equal(std::span(tint).first(3), rgb));
            CHECK(tint[3] == 0.73129f);
            tint.fill(0.0f);
            REQUIRE(kit::detail::read_colour(item.rgba, tint, false));
            CHECK(tint == GREEN);
        }
        std::array<f32, 4> tint = {};
        REQUIRE(kit::detail::read_colour(" [0.25,0.5,0.75,0.12345] ", tint, false));
        CHECK(tint[3] == 0.12345f);
        REQUIRE(kit::detail::read_colour("#123456", tint, false));
        CHECK(tint[3] == 0.12345f);
        REQUIRE(kit::detail::read_colour("rgba(1,0,0,1)", std::span(tint).first(3), false));
        CHECK(tint[3] == 0.12345f);
    }

    TEST_CASE("colour_field - a malformed or overflowing paste is atomic even in the last channel") {
        constexpr std::array<f32, 4> ORIGINAL = {0.21f, 0.38f, 0.67f, 0.93f};
        auto tint = ORIGINAL;
        for (const std::string_view bad : {
               "", "  ", "#12", "#1122334z", "4294967296", "-1", "1.2", "42x", "rgb(0,0,1)", "rgba(1,1)",
               "[1,1,1,1,1]", "[1,1,null]", "rgba(1,0,0,1e400)", "rgba(0,1,0,-1)", "rgba255(0,0,0.5)",
               "hsva(361,50,80)", "hsva(60,101,80)", "hsva(60,50,-1)", "hsva(60,50,80,101)",
               "rgba(0,0,1e39)", "hsva(0,50,1e41)"
             }) {
            CAPTURE(bad);
            CHECK_FALSE(kit::detail::read_colour(bad, tint, true));
            CHECK(tint == ORIGINAL);
        }
        const auto rgb = std::span(tint).first(3);
        CHECK_FALSE(kit::detail::read_colour("16777216", rgb, false));
        CHECK_FALSE(kit::detail::read_colour("rgba255(0,0,256)", rgb, false));
        CHECK_FALSE(kit::detail::read_colour("rgba(0,-1,0)", rgb, false));
        CHECK(tint == ORIGINAL);
        REQUIRE(kit::detail::read_colour("16777215", rgb, false));
        CHECK(tint[3] == ORIGINAL[3]);
        REQUIRE(kit::detail::read_colour("4294967295", tint, false));
        CHECK(std::ranges::all_of(tint, [](f32 value) { return value == 1.0f; }));
    }

    TEST_CASE("colour_field - only glow accepts V above 100 percent and packed copies use its visible hue") {
        std::array<f32, 4> tint = {};
        constexpr std::string_view GLOW = "hsva(30, 100, 200, 50)";
        CHECK_FALSE(kit::detail::read_colour(GLOW, tint, false));
        CHECK(tint[0] == 0.0f);
        REQUIRE(kit::detail::read_colour(GLOW, tint, true));
        constexpr std::array<f32, 4> EXPECTED = {2.0f, 1.0f, 0.0f, 0.5f};
        CHECK(tint == EXPECTED);
        CHECK(kit::detail::colour_text(tint, true, "hsva") == GLOW);
        CHECK(kit::detail::colour_text(tint, true, "rgba255") == "rgba255(510, 255, 0, 128)");
        CHECK(kit::detail::colour_text(tint, true, "hex") == "#ff800080");
        CHECK(kit::detail::colour_text(tint, true, "integer") == std::to_string(0xff800080u));
        CHECK_FALSE(kit::detail::read_colour("hsva(30,100,200,101)", tint, true));
        CHECK(tint == EXPECTED);
    }

    TEST_CASE("colour_field - grey keeps its hue and black also keeps saturation across HSVA edits") {
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        std::array<f32, 4> tint = {0.5f, 0.5f, 0.5f, 0.7321f};
        colour_field_props props = {.alpha = false};
        const rect area = rect::at({20.0f, 60.0f}, {380.0f, 22.0f});
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                (void) kit::detail::colour_row("tint", tint, props, area, "hsva");
            });
        };
        draw();
        enter_text(recorded(frame, "##x").id, "240", draw);
        CHECK(frame.kit().record().text_of(recorded(frame, "##x")) == "240 \xC2\xB0");
        CHECK(tint[0] == tint[2]);
        enter_text(recorded(frame, "##y").id, "100", draw);
        CHECK(tint[0] == 0.0f);
        CHECK(tint[2] == 0.5f);
        enter_text(recorded(frame, "##z").id, "0", draw);
        CHECK(tint[2] == 0.0f);
        draw();
        CHECK(frame.kit().record().text_of(recorded(frame, "##y")) == "100 %");
        enter_text(recorded(frame, "##z").id, "200", draw);
        CHECK(tint[2] == 1.0f);
        props.hdr = true;
        draw();
        enter_text(recorded(frame, "##z").id, "200", draw);
        CHECK(tint[0] == 0.0f);
        CHECK(tint[1] == 0.0f);
        CHECK(tint[2] == 2.0f);
        CHECK(tint[3] == 0.7321f);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("colour_field - alternate views leave full precision alone until edited and Escape restores it") {
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        constexpr std::array<f32, 4> ORIGINAL = {0.12345f, 0.21678f, 0.87654f, 0.65432f};
        auto tint = ORIGINAL;
        std::string_view form = {};
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                const rect area = rect::at({20.0f, 60.0f}, {380.0f, 22.0f});
                (void) kit::detail::colour_row("tint", tint, {.alpha = false}, area, form);
            });
        };
        for (const std::string_view chosen : {"rgba", "hex", "hsva", "integer", "rgba255"}) {
            form = chosen;
            draw();
            CHECK(tint == ORIGINAL);
            CHECK(frame.kit().record().find("##w") == nullptr);
        }
        const math::vec2 from = recorded(frame, "##x").bounds.centre();
        const math::vec2 to = from + math::vec2(24.0f, 0.0f);
        press(frame, from, draw);
        frame.set_mouse(to, true);
        draw();
        REQUIRE(tint[0] > ORIGINAL[0]);
        CHECK(tint[1] == ORIGINAL[1]);
        CHECK(tint[3] == ORIGINAL[3]);
        tap(ImGuiKey_Escape, draw);
        release(frame, to, draw);
        CHECK(tint == ORIGINAL);
        enter_text(recorded(frame, "##y").id, "102", draw);
        CHECK(tint[1] == 102.0f / 255.0f);
        CHECK(tint[0] == ORIGINAL[0]);
        CHECK(tint[2] == ORIGINAL[2]);
        CHECK(tint[3] == ORIGINAL[3]);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("colour_field - typed Hex and Integer refuse overflow or a stale commit and keep hidden alpha") {
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        std::array<f32, 4> tint = {0.1f, 0.2f, 0.3f, 0.65432f};
        std::string_view form = "hex";
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                const rect area = rect::at({20.0f, 60.0f}, {380.0f, 22.0f});
                (void) kit::detail::colour_row("tint", tint, {.alpha = false}, area, form);
            });
        };
        draw();
        enter_text(recorded(frame, "##tint").id, "#00ff00", draw);
        constexpr std::array<f32, 4> GREEN = {0.0f, 1.0f, 0.0f, 0.65432f};
        CHECK(tint == GREEN);
        enter_text(recorded(frame, "##tint").id, "#00ff0g", draw);
        CHECK(tint == GREEN);
        form = "integer";
        draw();
        enter_text(recorded(frame, "##tint").id, "16777216", draw);
        CHECK(tint == GREEN);
        enter_text(recorded(frame, "##tint").id, "255", draw);
        CHECK(tint[1] == 0.0f);
        CHECK(tint[2] == 1.0f);
        enter_on(recorded(frame, "##tint").id);
        draw();
        draw();
        kit_test::type_text("0");
        draw();
        tint = GREEN;
        tap(ImGuiKey_Enter, draw);
        CHECK(tint == GREEN);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("colour_field - the row rounds for display, edits the full value, and keeps a hidden alpha") {
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        std::array<f32, 4> tint = {0.72198f, 0.25f, 0.5f, 0.75f};
        colour_field_props props = {.alpha = false};
        const rect bounds = rect::at(math::vec2(20.0f, 60.0f), math::vec2(282.0f, 22.0f));
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                (void) colour_field("tint", tint, props, bounds);
            });
        };
        frame.set_mouse(math::vec2(500.0f, 500.0f), false);
        draw();
        const frame_record &record = frame.kit().record();
        CHECK(record.count(widget_kind::NUMBER_FIELD) == 3);
        CHECK(record.find("##w") == nullptr);
        CHECK(record.text_of(recorded(frame, "##x")) == "0.722");
        CHECK(recorded(frame, "tint").bounds.max.x == 276.0f);
        CHECK(recorded(frame, COLOUR_FIELD_SWATCH_KEY).bounds == rect::at({280.0f, 60.0f}, {22.0f, 22.0f}));
        enter_on(recorded(frame, "##x").id);
        draw();
        draw();
        CHECK(frame.kit().edits().buffer() == "0.72198");
        tap(ImGuiKey_Escape, draw);
        CHECK(tint[0] == 0.72198f);
        enter_text(recorded(frame, "##y").id, "3.5", draw);
        CHECK(tint[1] == 1.0f);
        props.hdr = true;
        draw();
        enter_text(recorded(frame, "##y").id, "3.5", draw);
        enter_text(recorded(frame, "##z").id, "-2", draw);
        CHECK(tint[1] == 3.5f);
        CHECK(tint[2] == -2.0f);
        CHECK(tint[3] == 0.75f);
        props.alpha = true;
        draw();
        CHECK(record.count(widget_kind::NUMBER_FIELD) == 4);
        CHECK(record.text_of(recorded(frame, "##w")) == "0.75");
        (void) frame.frame([&] {
            (void) colour_field("rgb", std::span(tint).first(3), {}, bounds);
        });
        CHECK(record.count(widget_kind::NUMBER_FIELD) == 3);
        CHECK(record.find("##w") == nullptr);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("colour_field - the previews copy and paste hex and accept a dropped colour as one edit") {
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        capture_clipboard();
        std::array<f32, 4> source = {1.0f, 0.0f, 0.0f, 1.0f};
        std::array<f32, 4> target = {0.0f, 1.0f, 0.0f, 0.5f};
        edit_log first = {};
        edit_log second = {};
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                first.add(colour_field("source", source, {}, rect::at({20.0f, 20.0f}, {280.0f, 22.0f})));
                second.add(colour_field("target", target, {}, rect::at({20.0f, 100.0f}, {280.0f, 22.0f})));
            });
        };
        const math::vec2 from(289.0f, 31.0f);
        const math::vec2 to(289.0f, 111.0f);
        frame.set_mouse(from, false);
        draw();
        draw();
        SUBCASE("Copy Hex and Paste Hex") {
            const auto choose = [&](math::vec2 position, std::string_view command) {
                frame.set_mouse(position, false);
                draw();
                ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, true);
                draw();
                ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, false);
                draw();
                draw();
                ImGui::ActivateItemByID(recorded(frame, command).id);
                draw();
                draw();
            };
            choose(from, COPY_HEX_ITEM);
            CHECK(sClipboard == "#ff0000");
            choose(to, PASTE_HEX_ITEM);
        }
        SUBCASE("Drop") {
            frame.set_mouse(from, true);
            draw();
            frame.set_mouse(from + math::vec2(0.0f, 30.0f), true);
            draw();
            frame.set_mouse(to, true);
            draw();
            draw();
            frame.set_mouse(to, false);
            draw();
            draw();
        }
        CHECK(source == std::array<f32, 4>{1.0f, 0.0f, 0.0f, 1.0f});
        CHECK(target == source);
        CHECK(first == edit_log{});
        CHECK(second == edit_log{1, 1, 1, 0});
        CHECK(ImGui::GetCurrentContext()->OpenPopupStack.Size == 0);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("regression - phase4b images-2 a float colour's picker holds 0 to 1 with its hex unless HDR is allowed") {
        // Every float colour opened the HDR picker (colour_swatch_props::hdr defaulted to true): a sprite's 0 to 1
        // colour had no hex and unclamped channels.
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        CHECK_FALSE(colour_swatch_props{}.hdr);
        std::array<f32, 4> tint = {1.0f, 0.5f, 0.25f, 1.0f};
        edit_log log = {};
        const rect bounds = rect::at(math::vec2(106.0f, 60.0f), math::vec2(198.0f, 22.0f));
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                log.add(colour_swatch("tint", std::span<f32>(tint), {}, bounds));
            });
        };
        frame.set_mouse(math::vec2(600.0f, 500.0f), false);
        draw();
        click_at(frame, bounds.centre(), draw);
        REQUIRE(ImGui::GetCurrentContext()->OpenPopupStack.Size == 1);
        // The hex spells the colour, and the channels are held to 0 to 1: one typed past 1 is held at 1.
        const record_item *hex = frame.kit().record().find("##hex");
        REQUIRE(hex != nullptr);
        CHECK(frame.kit().record().text_of(*hex) == "#ff8040");
        enter_text(recorded(frame, "##y").id, "3.5", draw);
        CHECK(tint[1] == 1.0f);
        enter_text(recorded(frame, "##z").id, "-2", draw);
        CHECK(tint[2] == 0.0f);
        // A hex typed writes every channel.
        enter_text(recorded(frame, "##hex").id, "#204060", draw);
        CHECK(tint[0] == doctest::Approx(32.0f / 255.0f));
        CHECK(tint[1] == doctest::Approx(64.0f / 255.0f));
        CHECK(tint[2] == doctest::Approx(96.0f / 255.0f));
        CHECK(log.committed == 3);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("shown_hdr_colour - an HDR colour divided by its intensity keeps its hue, the alpha as it is") {
        // (2.4, 1.2, 0.36) is orange; each channel clamped would be yellow.
        CHECK(shown_hdr_colour(std::array<f32, 3>{2.4f, 1.2f, 0.36f}) == theme_colour{255, 128, 38, 255});
        CHECK(shown_colour(std::array<f32, 3>{2.4f, 1.2f, 0.36f}) == theme_colour{255, 255, 92, 255});
        // Within 0 to 1 it is shown_colour; the alpha is never divided.
        CHECK(shown_hdr_colour(std::array<f32, 3>{0.5f, 0.25f, 0.0f}) == theme_colour{128, 64, 0, 255});
        CHECK(shown_hdr_colour(std::array<f32, 4>{4.0f, 2.0f, 0.0f, 0.5f}) == theme_colour{255, 128, 0, 128});
        // A channel that is no number or below 0 sets no intensity and shows as 0.
        const f32 nan = std::numeric_limits<f32>::quiet_NaN();
        const f32 inf = std::numeric_limits<f32>::infinity();
        CHECK(shown_hdr_colour(std::array<f32, 3>{nan, 2.0f, -1.0f}) == theme_colour{0, 255, 0, 255});
        CHECK(shown_hdr_colour(std::array<f32, 3>{inf, 0.5f, 0.5f}) == theme_colour{0, 128, 128, 255});
    }

    TEST_CASE("regression - phase4b images-1 a 5-character value shows whole in each component at 199 px and 198 px") {
        // The inspector's vector fields were 46 px (14 px tags, 6 apart, in a 192 px slot), too narrow for -1.25 in
        // the bundled Fira Code at 100 %: the owner's render has 15 px tags, 48 px fields, 5 apart.
        kit_test::kit_test_frame frame(math::vec2(800.0f, 400.0f));
        const theme &midnight = kit_test::builtin("Midnight");
        const std::array<std::filesystem::path, 1> folders = {editor_test::bundled_font_folder()};
        frame.kit().apply_theme(midnight, 1.0f);
        CONJURE_REQUIRE_OK(frame.kit().type().try_rebuild(midnight, 1.0f, folders));
        const token_set &tokens = frame.kit().tokens();
        const f32 text = frame.kit().metrics().measure(type_role::MONO, "-1.25").x;
        for (const f32 width : {199.0f, 198.0f}) {
            CAPTURE(width);
            const rect values = rect::at(math::vec2(106.0f, 40.0f), math::vec2(width, 22.0f));
            const row_arrangement placed = arrange_vector(3, values, tokens);
            for (usize component = 0; component < 3; ++component) {
                CAPTURE(component);
                CHECK(placed.box(component * 2).extent == 15.0f);
                const f32 room = placed.box(component * 2 + 1).extent - tokens.px(metric::PAD_FIELD) * 2.0f;
                CHECK(text <= room);
            }
        }
        frame.kit().set_metrics(nullptr);
    }
}

TEST_SUITE("editor/kit/fields") {
    TEST_CASE("regression - phase4b tools-5 an HDR swatch's hex spells the hue it shows, and a drop keeps that hue") {
        // The drag's chip and Copy hex spelt each channel clamped (#ffff5c, a yellow) for an orange that the swatch
        // shows #ff8026, and a drop on an 8-bit swatch wrote the yellow.
        kit_test::kit_test_frame frame;
        capture_clipboard();
        std::array<f32, 3> glow = {2.4f, 1.2f, 0.36f};
        theme_colour target = {0, 0, 0, 255};
        const rect glowBounds = rect::at(math::vec2(20.0f, 20.0f), math::vec2(100.0f, 22.0f));
        const rect targetBounds = rect::at(math::vec2(20.0f, 100.0f), math::vec2(100.0f, 22.0f));
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                (void) colour_swatch("glow", std::span<f32>(glow), {.hdr = true}, glowBounds);
                (void) colour_swatch("target", target, {}, targetBounds);
            });
        };
        const auto label_shown = [&](std::string_view text) {
            for (const record_item &item : frame.kit().record().items()) {
                if (item.kind == widget_kind::LABEL && frame.kit().record().text_of(item) == text) {
                    return true;
                }
            }
            return false;
        };
        REQUIRE(shown_hdr_colour(glow) == theme_colour{0xff, 0x80, 0x26, 0xff});
        draw();
        // Carried: the chip under the pointer reads the hue the swatch shows.
        frame.set_mouse(glowBounds.centre(), false);
        draw();
        frame.set_mouse(glowBounds.centre(), true);
        draw();
        frame.set_mouse(glowBounds.centre() + math::vec2(0.0f, 30.0f), true);
        draw();
        frame.set_mouse(targetBounds.centre(), true);
        draw();
        draw();
        CHECK(label_shown("#ff8026"));
        CHECK_FALSE(label_shown("#ffff5c"));
        // Dropped on the 8-bit swatch: that hue, divided by its intensity.
        frame.set_mouse(targetBounds.centre(), false);
        draw();
        draw();
        CHECK(target == theme_colour{0xff, 0x80, 0x26, 0xff});
        CHECK(glow == std::array<f32, 3>{2.4f, 1.2f, 0.36f});
        // Copy hex: the same hex.
        frame.set_mouse(glowBounds.centre(), false);
        draw();
        ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, true);
        draw();
        ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Right, false);
        draw();
        draw();
        const record_item *copy = frame.kit().record().find(COPY_HEX_ITEM);
        REQUIRE(copy != nullptr);
        ImGui::ActivateItemByID(copy->id);
        draw();
        draw();
        CHECK(sClipboard == "#ff8026");
    }

    TEST_CASE("regression - phase4b tools-6 a float swatch's picker keeps the HDR choice it opened with while up") {
        // The inspector decides HDR from the value too: a drag that brought an HDR value into 0 to 1 turned the open
        // picker into a clamped one, its hex appearing and its channels held at 1 under the drag.
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        std::array<f32, 4> colour = {1.5f, 0.8f, 0.8f, 1.0f};
        bool hdr = true;
        const rect bounds = rect::at(math::vec2(106.0f, 60.0f), math::vec2(198.0f, 22.0f));
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                (void) colour_swatch("tint", std::span<f32>(colour), {.hdr = hdr}, bounds);
            });
        };
        frame.set_mouse(math::vec2(600.0f, 500.0f), false);
        draw();
        click_at(frame, bounds.centre(), draw);
        REQUIRE(ImGui::GetCurrentContext()->OpenPopupStack.Size == 1);
        CHECK(frame.kit().record().find("##hex") == nullptr);
        // The value comes into 0 to 1 and the caller no longer asks for HDR: the open picker stays as it opened.
        colour[0] = 0.95f;
        hdr = false;
        draw();
        draw();
        REQUIRE(ImGui::GetCurrentContext()->OpenPopupStack.Size == 1);
        CHECK(frame.kit().record().find("##hex") == nullptr);
        // Its channels keep the HDR limits: the red typed back past 1 stays.
        enter_text(recorded(frame, "##x").id, "1.5", draw);
        CHECK(colour[0] == 1.5f);
        // Closed by a click outside (which keeps the colour) and opened again: the caller's choice now.
        click_at(frame, math::vec2(700.0f, 560.0f), draw);
        REQUIRE(ImGui::GetCurrentContext()->OpenPopupStack.Size == 0);
        click_at(frame, bounds.centre(), draw);
        REQUIRE(ImGui::GetCurrentContext()->OpenPopupStack.Size == 1);
        CHECK(frame.kit().record().find("##hex") != nullptr);
        frame.kit().set_metrics(nullptr);
    }
}

/*===========================================================================*/
// #316: the path field asks the kit context's picker, which waits for the person

TEST_SUITE("editor/kit/fields") {
    TEST_CASE("path_field - a path chosen with the picker fills the field as a commit, a cancel leaves it") {
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        std::optional<std::string> answer = std::string("/home/my games/level one");
        u32 asks = 0;
        std::string asked = {};
        frame.kit().set_picker({.pick = [&](const path_request &request) {
            ++asks;
            asked = std::format("{} {} {}", static_cast<u32>(request.kind), request.extensions, request.folder);
            return answer;
        }});
        std::string value = "typed";
        edit_log log = {};
        const rect bounds = rect::at(math::vec2(20.0f, 20.0f), math::vec2(300.0f, 22.0f));
        path_field_props props = {.extensions = "json", .folder = "/home"};
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                log.add(path_field("path", value, props, bounds));
            });
        };
        const math::vec2 dots(bounds.max.x - 4.0f, bounds.centre().y);
        click_at(frame, dots, draw);
        CHECK(asks == 1);
        CHECK(asked == "0 json /home");
        CHECK(value == "/home/my games/level one");
        // A whole edit in one frame, as the enum field's choice: it starts as well as commits.
        CHECK(log.started == 1);
        CHECK(log.changed == 1);
        CHECK(log.committed == 1);
        CHECK_FALSE(recorded(frame, "pick").has(item_state_flags::DISABLED));
        // A cancel, from a folder field that opens at its own path: the field keeps the path and reports nothing.
        answer = std::nullopt;
        props = {.kind = path_kind::PICK_FOLDER};
        log = {};
        click_at(frame, dots, draw);
        CHECK(asks == 2);
        CHECK(asked == "1  /home/my games/level one");
        CHECK(value == "/home/my games/level one");
        CHECK(log == edit_log{});
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("path_field - #469 its suffix is its text field's, never in the path the picker is asked with") {
        kit_test::kit_test_frame frame;
        // The bundled fonts: fixed metrics give a text its size but draw no letters.
        const theme &midnight = kit_test::builtin("Midnight");
        const std::array<std::filesystem::path, 1> folders = {editor_test::bundled_font_folder()};
        CONJURE_REQUIRE_OK(frame.kit().type().try_rebuild(midnight, 1.0f, folders));
        std::string asked = {};
        frame.kit().set_picker({.pick = [&](const path_request &request) {
            asked = std::string(request.folder);
            return std::optional<std::string>("/other");
        }});
        std::string value = "/games";
        const rect bounds = rect::at(math::vec2(20.0f, 20.0f), math::vec2(300.0f, 26.0f));
        const std::function<void()> draw = [&] {
            const ImGuiWindow *window = frame.frame([&] {
                const path_field_props props = {.kind = path_kind::PICK_FOLDER, .suffix = "/My Game"};
                (void) path_field("path", value, props, bounds);
            });
            const ImDrawList &drawList = kit_test::window_draw_list(window);
            CHECK(kit_test::count_vertices(drawList, colour_of(frame, colour_token::FAINT)) > 0);
        };
        click_at(frame, math::vec2(bounds.max.x - 4.0f, bounds.centre().y), draw);
        CHECK(asked == "/games");
        CHECK(value == "/other");
    }

    TEST_CASE("path_field - with no picker, an unavailable one or READ_ONLY, the button is disabled and never asks") {
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        std::string value = "kept";
        const rect bounds = rect::at(math::vec2(20.0f, 20.0f), math::vec2(300.0f, 22.0f));
        path_field_props props = {.kind = path_kind::PICK_FOLDER};
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                (void) path_field("path", value, props, bounds);
            });
        };
        const math::vec2 dots(bounds.max.x - 4.0f, bounds.centre().y);
        click_at(frame, dots, draw);
        CHECK(value == "kept");
        CHECK(recorded(frame, "pick").has(item_state_flags::DISABLED));
        u32 asks = 0;
        frame.kit().set_picker({
          .pick = [&](const path_request &) {
              ++asks;
              return std::optional<std::string>("/elsewhere");
          },
          .unavailable = "No file picker found (zenity or kdialog): type the path, or install one.",
        });
        click_at(frame, dots, draw);
        CHECK(asks == 0);
        CHECK(value == "kept");
        CHECK(recorded(frame, "pick").has(item_state_flags::DISABLED));
        // A picker that would answer, under a READ_ONLY mark: a read-only path is never changed (widget.h), through
        // the dialog either, and the tooltip says why.
        frame.kit().set_picker({.pick = [&](const path_request &) {
            ++asks;
            return std::optional<std::string>("/elsewhere");
        }});
        draw();
        CHECK_FALSE(recorded(frame, "pick").has(item_state_flags::DISABLED));
        props.marks = field_mark_flags::READ_ONLY;
        click_at(frame, dots, draw);
        CHECK(asks == 0);
        CHECK(value == "kept");
        CHECK(recorded(frame, "pick").has(item_state_flags::DISABLED));
        // The press held the pointer's tooltips until it moves (kit_context::tooltip_allowed): a pixel along, on "...".
        frame.set_mouse(dots - math::vec2(1.0f, 0.0f), false);
        for (i32 index = 0; index < 40; ++index) {
            draw();
        }
        bool told = false;
        for (const record_item &item : frame.kit().record().items()) {
            told = told || frame.kit().record().text_of(item) == "This path is read-only";
        }
        CHECK(told);
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("path_field - live, the path follows the typing and Enter submits it, not live it waits for a commit") {
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        std::string live = {};
        std::string plain = {};
        edit_log log = {};
        u32 submits = 0;
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                const rect liveBounds = rect::at(math::vec2(20.0f, 20.0f), math::vec2(300.0f, 22.0f));
                const edit_result result = path_field("live", live, {.live = true}, liveBounds);
                log.add(result);
                submits += result.submitted ? 1 : 0;
                const rect plainBounds = rect::at(math::vec2(20.0f, 60.0f), math::vec2(300.0f, 22.0f));
                (void) path_field("plain", plain, {}, plainBounds);
            });
        };
        draw();
        enter_on(recorded(frame, "##live").id);
        draw();
        draw();
        kit_test::type_text("one.png");
        draw();
        CHECK(live == "one.png");
        CHECK(log.changed > 0);
        CHECK(log.committed == 0);
        // Enter keeps the path and is reported as a submit (the Assets panel imports on it).
        tap(ImGuiKey_Enter, draw);
        draw();
        CHECK(live == "one.png");
        CHECK(submits == 1);
        CHECK(active_id() == 0);
        // Not live: the path changes only on the commit.
        enter_on(recorded(frame, "##plain").id);
        draw();
        draw();
        kit_test::type_text("two.png");
        draw();
        CHECK(plain.empty());
        tap(ImGuiKey_Enter, draw);
        CHECK(plain == "two.png");
        frame.kit().set_metrics(nullptr);
    }

    TEST_CASE("path_field - takeFocus starts the edit of its text, and a pick then replaces what was typed") {
        kit_test::kit_test_frame frame;
        const fixed_text_metrics metrics;
        frame.kit().set_metrics(&metrics);
        frame.kit().set_picker({.pick = [](const path_request &) {
            return std::optional<std::string>("/picked");
        }});
        std::string value = {};
        bool focus = true;
        const rect bounds = rect::at(math::vec2(20.0f, 20.0f), math::vec2(300.0f, 22.0f));
        const std::function<void()> draw = [&] {
            (void) frame.frame([&] {
                (void) path_field("path", value, {.takeFocus = focus}, bounds);
            });
            focus = false;
        };
        draw();
        CHECK(active_id() == recorded(frame, "##path").id);
        draw();
        kit_test::type_text("/typed");
        draw();
        click_at(frame, math::vec2(bounds.max.x - 4.0f, bounds.centre().y), draw);
        draw();
        CHECK(value == "/picked");
        CHECK(active_id() == 0);
        frame.kit().set_metrics(nullptr);
    }

    /*-----------------------------------------------------------------------*/
    // A number field's track

    TEST_CASE("arrange_number_track - 60 px in at 100 %, to 10 px before the edge, and nowhere under 40 px") {
        const token_set tokens = make_token_set(kit_test::builtin("Midnight"));
        const rect drawn = rect::at(math::vec2(20.0f, 100.0f), math::vec2(190.0f, 22.0f));
        const rect track{math::vec2(80.0f, 110.0f), math::vec2(200.0f, 113.0f)};
        CHECK(arrange_number_track(drawn, 0.0f, tokens) == track);
        // Six characters of a limit move nothing. A longer one starts the track where it no longer touches the knob.
        CHECK(arrange_number_track(drawn, 43.2f, tokens) == track);
        CHECK(arrange_number_track(drawn, 72.0f, tokens).min.x == 108.0f);
        CHECK(arrange_number_track(drawn, 72.0f, tokens).max.x == 200.0f);
        const auto wide = [&](f32 width) {
            return arrange_number_track(rect::at(drawn.min, math::vec2(width, 22.0f)), 0.0f, tokens);
        };
        CHECK(wide(110.0f).width() == 40.0f);
        CHECK(wide(109.0f).empty());
        CHECK(wide(0.0f).empty());
        const token_set large = make_token_set(kit_test::builtin("Midnight"), 2.0f);
        const rect twice = rect::at(math::vec2(20.0f, 100.0f), math::vec2(380.0f, 44.0f));
        CHECK(arrange_number_track(twice, 0.0f, large) == rect{math::vec2(140.0f, 119.0f), math::vec2(380.0f, 125.0f)});
    }

    TEST_CASE("number_field - a track's line, filled part, and knob at rest, hovered, dragged, and disabled") {
        track_probe<f32> probe(0.6f);
        const theme_colour accent = colour_of(probe.frame, colour_token::ACCENT);
        const theme_colour strong = colour_of(probe.frame, colour_token::STRONG);
        const theme_colour grey = colour_of(probe.frame, colour_token::DISABLED_TEXT);
        const rect line{math::vec2(80.0f, 110.0f), math::vec2(200.0f, 113.0f)};
        const rect filled{line.min, math::vec2(152.0f, 113.0f)};
        // The knob's middle is at 152: 9 px wide from 148 on at rest, 11 px from 147 on otherwise. Its outermost
        // opaque vertices lie half a pixel inside.
        constexpr f32 SMALL_END = 156.5f;
        constexpr f32 LARGE_END = 157.5f;
        constexpr f32 SLACK = 0.3f;
        probe.draw();
        SUBCASE("at rest: a small knob in accent, the value at the left") {
            CHECK(probe.text() == "0.6");
            CHECK(kit_test::near(probe.painted(probe.line()), line));
            const rect part{math::vec2(80.5f, 107.5f), math::vec2(SMALL_END, 115.5f)};
            CHECK(kit_test::near(probe.painted(accent), part, SLACK));
            // Only a real font leaves text vertices to look for.
            const theme &midnight = kit_test::builtin("Midnight");
            const std::array<std::filesystem::path, 1> folders = {editor_test::bundled_font_folder()};
            CONJURE_REQUIRE_OK(probe.frame.kit().type().try_rebuild(midnight, 1.0f, folders));
            probe.frame.kit().set_metrics(nullptr);
            probe.draw();
            const rect text = probe.painted(strong);
            CHECK(text.width() > 10.0f);
            CHECK(text.min.x >= 26.0f);
            CHECK(text.max.x < 74.5f);
        }
        SUBCASE("hovered, wherever on the field: a larger one in strong") {
            probe.point(30.0f, false);
            probe.point(30.0f, false);
            CHECK(kit_test::near(probe.painted(accent), filled));
            CHECK(std::abs(probe.painted(strong).max.x - LARGE_END) <= SLACK);
        }
        SUBCASE("the gallery's previews show it too") {
            for (const item_state_flags look : {item_state_flags::HOVERED, item_state_flags::HELD}) {
                probe.look = look;
                probe.draw();
                CHECK(std::abs(probe.painted(strong).max.x - LARGE_END) <= SLACK);
            }
        }
        SUBCASE("dragged: the same, with the pointer off the field") {
            probe.press_at(152.0f);
            probe.frame.set_mouse(math::vec2(400.0f, 300.0f), true);
            probe.draw();
            CHECK(probe.value == 1.0f);
            CHECK(std::abs(probe.painted(strong).max.x - 205.5f) <= SLACK);
            CHECK(recorded(probe.frame, "##share").line == colour_token::ACCENT);
        }
        SUBCASE("disabled: in grey, without accent") {
            probe.disabled = true;
            probe.point(152.0f, false);
            probe.point(152.0f, false);
            CHECK(probe.count(accent) == 0);
            CHECK(probe.count(strong) == 0);
            CHECK(probe.count(probe.line()) == 0);
            CHECK(std::abs(probe.painted(grey).max.x - SMALL_END) <= SLACK);
            const theme_colour dimmed = colour_of(probe.frame, colour_token::DISABLED_LINE);
            CHECK(kit_test::near(probe.painted(mix_theme_colours(dimmed, grey, 0.5f)), filled));
            probe.press_at(100.0f);
            CHECK(probe.value == 0.6f);
        }
    }

    TEST_CASE("number_field - the knob goes to a press on the track and drags to the exact limits, in one edit") {
        track_probe<f64> probe(0.25);
        probe.press_at(170.0f);
        CHECK(probe.value == 0.75);
        CHECK(probe.log == edit_log{1, 1, 0, 0});
        // Held still, it writes nothing more.
        probe.draw();
        CHECK(probe.log == edit_log{1, 1, 0, 0});
        probe.point(1000.0f, true);
        CHECK(probe.value == 1.0);
        probe.point(-1000.0f, true);
        CHECK(probe.value == 0.0);
        // 0.50833 with the digits that tell a pixel's step of 0.0083 apart.
        probe.point(141.0f, true);
        CHECK(probe.value == 0.508);
        CHECK(probe.text() == "0.508");
        probe.point(141.0f, false);
        probe.draw();
        CHECK(probe.log == edit_log{1, 4, 1, 0});
        CHECK(active_id() == 0);
        // The field right of the track belongs to its end.
        wait(probe.draw);
        probe.press_at(207.0f);
        CHECK(probe.value == 1.0);
        probe.point(207.0f, false);
        CHECK(probe.log == edit_log{2, 5, 2, 0});
    }

    TEST_CASE("number_field - a press on the knob takes it as it is, and back in its place it has every digit again") {
        constexpr f64 EXACT = 0.2503123456;
        track_probe<f64> probe(EXACT);
        const auto &session = probe.frame.kit().edits();
        // The knob's middle is at 110.04.
        probe.press_at(113.0f);
        CHECK(active_id() == probe.id);
        CHECK(session.holds_value());
        CHECK(probe.value == EXACT);
        probe.point(113.0f, false);
        CHECK(probe.log == edit_log{});
        CHECK_FALSE(session.owns(probe.id));
        CHECK(active_id() == 0);
        wait(probe.draw);
        probe.press_at(113.0f);
        probe.point(114.0f, true);
        CHECK(probe.value == 0.259);        // a pixel further, not where the pointer is (0.283)
        probe.point(113.0f, true);
        CHECK(probe.value == EXACT);
        probe.point(113.0f, false);
        CHECK(probe.value == EXACT);
        CHECK(probe.log == edit_log{1, 2, 0, 1});
    }

    TEST_CASE("number_field - beside a track a click on the value types, and one on the track never does") {
        track_probe<f64> probe(0.25);
        auto &session = probe.frame.kit().edits();
        SUBCASE("on the value") {
            probe.press_at(30.0f);
            CHECK(session.number_press(false).has_value());     // the start of a scrub, as in a plain field
            probe.point(30.0f, false);
            REQUIRE(session.owns(probe.id));
            probe.draw();
            CHECK(probe.count(probe.line()) == 0);              // the text has the whole field
            kit_test::type_text("7");
            probe.draw();
            tap(ImGuiKey_Enter, probe.draw);
            CHECK(probe.value == 1.0);
            CHECK(probe.count(probe.line()) > 0);
            CHECK(probe.log.committed == 1);
        }
        SUBCASE("a drag from the value scrubs") {
            probe.press_at(30.0f);
            probe.point(50.0f, true);
            CHECK(probe.value == doctest::Approx(0.45));
            CHECK(session.number_press(true).has_value());
            probe.point(50.0f, false);
            CHECK(probe.log.committed == 1);
        }
        SUBCASE("on the track, twice at once") {
            for (int click = 0; click < 2; ++click) {
                probe.point(140.0f, false);
                probe.point(140.0f, true);
                CHECK_FALSE(session.owns(probe.id));
                probe.point(140.0f, false);
                CHECK_FALSE(session.owns(probe.id));
            }
            probe.draw();
            CHECK_FALSE(session.owns(probe.id));
            CHECK(probe.value == 0.5);
            CHECK(probe.log.committed == 1);
        }
        SUBCASE("Ctrl+click types anywhere") {
            kit_test::key(ImGuiMod_Ctrl, true);
            probe.press_at(140.0f);
            CHECK(session.owns(probe.id));
            CHECK(probe.value == 0.25);
        }
    }

    TEST_CASE("number_field - Escape takes a drag of the track back, to a value beyond the limit too") {
        track_probe<f64> probe(2.5);
        CHECK(probe.text() == "2.5");
        probe.press_at(140.0f);
        CHECK(probe.value == 0.5);
        probe.point(100.0f, true);
        kit_test::key(ImGuiKey_Escape, true);
        probe.draw();
        CHECK(probe.value == 2.5);
        CHECK(probe.log.cancelled == 1);
        CHECK(active_id() == 0);
        kit_test::key(ImGuiKey_Escape, false);
        // The button is still down, and the knob no longer follows it.
        probe.point(160.0f, true);
        CHECK(probe.value == 2.5);
        probe.point(160.0f, false);
        CHECK(probe.log.started == 1);
        CHECK(probe.log.committed == 0);
    }

    TEST_CASE("number_field - a value is shown beside its track as it is, whatever the limits, and never written") {
        struct shown {
            f64 value = 0.0;
            std::string_view text = {};
            f32 knob = 0.0f;                // its middle
        };
        const std::array<shown, 5> samples = {{
          {-3.0, "-3", 80.0f},
          {1.7, "1.7", 200.0f},
          {std::numeric_limits<f64>::infinity(), "inf", 200.0f},
          {0.1234567891, "0.123", 94.8f},
          {0.0, "0", 80.0f},
        }};
        for (const shown &sample : samples) {
            CAPTURE(sample.value);
            track_probe<f64> probe(sample.value);
            probe.draw();
            CHECK(probe.value == sample.value);
            CHECK(probe.log == edit_log{});
            CHECK(probe.text() == sample.text);
            const rect knob = probe.painted(colour_of(probe.frame, colour_token::ACCENT));
            CHECK(std::abs(knob.max.x - (sample.knob + 4.0f)) <= 0.8f);
        }
        track_probe<f64> none(std::numeric_limits<f64>::quiet_NaN());
        none.draw();
        CHECK(std::isnan(none.value));
        CHECK(none.log == edit_log{});
        CHECK(none.text() == "nan");
        CHECK(none.count(none.line()) > 0);
        CHECK(none.count(colour_of(none.frame, colour_token::ACCENT)) == 0);
    }

    TEST_CASE("number_field - without room for its value and a track, or without two limits, the plain field stays") {
        track_probe<f64> probe(0.25);
        REQUIRE(probe.count(probe.line()) > 0);
        SUBCASE("a narrow column") {
            probe.bounds.max.x = probe.bounds.min.x + 109.0f;
        }
        SUBCASE("a value the room left of the track cannot hold") {
            probe.value = 1234567.0;
        }
        SUBCASE("no upper limit") {
            probe.props.maximum = std::numeric_limits<f64>::infinity();
        }
        SUBCASE("limits the wrong way round") {
            probe.props.minimum = 2.0;
        }
        SUBCASE("nothing between the limits") {
            probe.props.minimum = 1.0;
        }
        SUBCASE("not asked for") {
            probe.props.track = false;
        }
        const f64 start = probe.value;
        probe.press_at(100.0f);
        CHECK(probe.count(probe.line()) == 0);
        CHECK(probe.value == start);
        CHECK(probe.frame.kit().edits().number_press(false).has_value());
        probe.point(100.0f, false);
        CHECK(probe.frame.kit().edits().owns(probe.id));
    }

    TEST_CASE("number_field - a track reaches the limits of every number type exactly, whole numbers in whole steps") {
        // Six whole numbers from -2 to 3, 24 px apart.
        CHECK(slide<i32>(0, -2.75, 3.9, 190.0f, {176.0f}) == 2);
        CHECK(slide<i32>(0, -2.75, 3.9, 190.0f, {176.0f, 78.0f}) == -2);
        CHECK(slide<i32>(0, -2.75, 3.9, 190.0f, {80.0f, 205.0f}) == 3);
        CHECK(slide<u64>(0, 0.0, 10.0, 190.0f, {116.0f}) == 3);
        CHECK(slide<f32>(0.01f, 0.0, 0.02, 190.0f, {115.0f}) == 0.0058f);
        CHECK(slide<f32>(0.01f, 0.0, 0.02, 190.0f, {115.0f, 200.0f}) == 0.02f);
        // The ten digits of this limit start the track at 108, where 65 million lie on a pixel.
        CHECK(slide<i64>(1, 0.0, 6000000000.0, 190.0f, {154.0f}) == 3000000000);
        CHECK(slide<i64>(1, 0.0, 6000000000.0, 190.0f, {154.0f, 155.0f}) == 3070000000);
        CHECK(slide<i64>(1, 0.0, 6000000000.0, 190.0f, {154.0f, 201.0f}) == 6000000000);
        constexpr f64 END = 9223372036854775808.0;
        CHECK(slide<i64>(1, -END, END, 300.0f, {318.0f}) == std::numeric_limits<i64>::max());
        CHECK(slide<i64>(1, -END, END, 300.0f, {318.0f, 10.0f}) == std::numeric_limits<i64>::min());
        CHECK(slide<i64>(1, -END, END, 300.0f, {318.0f, 245.0f}) == 0);
        CHECK(slide<f64>(0.0, -DBL_MAX, DBL_MAX, 400.0f, {415.0f}) == DBL_MAX);
        CHECK(slide<f64>(0.0, -DBL_MAX, DBL_MAX, 400.0f, {415.0f, 5.0f}) == -DBL_MAX);
        // A third of a pixel below zero is zero, and not the "-0.0" that a scene would store.
        const f64 zero = slide<f64>(1.0, -4.0, 10.0, 190.0f, {114.0f});
        CHECK(zero == 0.0);
        CHECK_FALSE(std::signbit(zero));
    }

    TEST_CASE("number_field - the knob of zero stands in the middle of the widest range there is") {
        track_probe<f64> probe(0.0);
        probe.props.minimum = -DBL_MAX;
        probe.props.maximum = DBL_MAX;
        probe.bounds.max.x = probe.bounds.min.x + 400.0f;
        probe.draw();
        const f32 middle = probe.painted(probe.line()).centre().x;
        const rect filled = probe.painted(colour_of(probe.frame, colour_token::ACCENT));
        CHECK(std::abs(filled.max.x - (middle + 4.5f)) <= 1.5f);
    }

    TEST_CASE("number_field - Left and Right step a field with a track, one edit a press, and stop at its limits") {
        track_probe<f64> probe(0.25);
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        // A click on the track leaves the keyboard on the field.
        probe.press_at(140.0f);
        probe.point(140.0f, false);
        probe.point(400.0f, false);
        REQUIRE(ImGui::GetCurrentContext()->NavId == probe.id);
        REQUIRE(probe.value == 0.5);
        probe.log = {};
        SUBCASE("a press each") {
            tap(ImGuiKey_RightArrow, probe.draw);
            CHECK(probe.value == doctest::Approx(0.51));
            CHECK(probe.log == edit_log{1, 1, 1, 0});
            tap(ImGuiKey_LeftArrow, probe.draw);
            tap(ImGuiKey_LeftArrow, probe.draw);
            CHECK(probe.value == doctest::Approx(0.49));
            CHECK(probe.log == edit_log{3, 3, 3, 0});
            CHECK(ImGui::GetCurrentContext()->NavId == probe.id);
            CHECK(active_id() == 0);
        }
        SUBCASE("a held one is a single edit") {
            kit_test::key(ImGuiKey_RightArrow, true);
            for (int index = 0; index < 60; ++index) {
                probe.draw();
            }
            CHECK(probe.value > 0.52);
            CHECK(probe.log.changed > 2);
            CHECK(probe.log.committed == 0);
            kit_test::key(ImGuiKey_RightArrow, false);
            probe.draw();
            CHECK(probe.log.started == 1);
            CHECK(probe.log.committed == 1);
        }
        SUBCASE("Escape takes a held one back") {
            kit_test::key(ImGuiKey_RightArrow, true);
            probe.draw();
            REQUIRE(probe.value > 0.5);
            tap(ImGuiKey_Escape, probe.draw);
            CHECK(probe.value == 0.5);
            CHECK(probe.log.cancelled == 1);
            CHECK(probe.log.committed == 0);
        }
        SUBCASE("at the limits") {
            probe.value = 0.995;
            tap(ImGuiKey_RightArrow, probe.draw);
            CHECK(probe.value == 1.0);
            tap(ImGuiKey_RightArrow, probe.draw);
            CHECK(probe.value == 1.0);
            CHECK(probe.log == edit_log{1, 1, 1, 0});
            probe.value = 0.0;
            tap(ImGuiKey_LeftArrow, probe.draw);
            CHECK(probe.value == 0.0);
            CHECK(probe.log == edit_log{1, 1, 1, 0});
        }
        SUBCASE("one that was down before the keyboard came to the field changes nothing") {
            ImGui::GetCurrentContext()->NavId = 0;
            kit_test::key(ImGuiKey_RightArrow, true);
            probe.draw();
            for (int index = 0; index < 60; ++index) {
                ImGui::GetCurrentContext()->NavId = probe.id;
                probe.draw();
            }
            CHECK(probe.value == 0.5);
            CHECK(probe.log == edit_log{});
        }
        SUBCASE("with Alt they are not the field's") {
            kit_test::key(ImGuiMod_Alt, true);
            probe.draw();
            tap(ImGuiKey_RightArrow, probe.draw);
            kit_test::key(ImGuiMod_Alt, false);
            CHECK(probe.value == 0.5);
            CHECK(probe.log == edit_log{});
        }
        SUBCASE("they stay the navigation's on a plain field") {
            probe.props.track = false;
            tap(ImGuiKey_RightArrow, probe.draw);
            CHECK(probe.value == 0.5);
            CHECK(probe.log == edit_log{});
        }
    }

    TEST_CASE("number_field - mixed values have a track without a knob, a read-only one has none") {
        track_probe<f64> probe(0.25);
        const theme_colour accent = colour_of(probe.frame, colour_token::ACCENT);
        SUBCASE("mixed") {
            probe.props.marks = field_mark_flags::MIXED;
            probe.point(30.0f, false);
            probe.point(30.0f, false);
            CHECK(probe.count(probe.line()) > 0);
            CHECK(probe.count(accent) == 0);
            CHECK(probe.count(colour_of(probe.frame, colour_token::STRONG)) == 0);
            // Where the first value's knob would be the press is one on the bare track.
            probe.press_at(112.0f);
            CHECK(probe.value == 0.267);
            CHECK(probe.count(colour_of(probe.frame, colour_token::STRONG)) > 0);
        }
        SUBCASE("read-only") {
            probe.props.marks = field_mark_flags::READ_ONLY;
            probe.draw();
            CHECK(probe.count(probe.line()) == 0);
            CHECK(probe.count(accent) == 0);
            probe.press_at(140.0f);
            CHECK(probe.value == 0.25);
            CHECK(probe.frame.kit().edits().owns(probe.id));
        }
    }

    TEST_CASE("number_field - a held track leaves the pointer in sight, keeps the wheel, and can be let go of") {
        track_probe<f64> probe(0.25);
        auto &session = probe.frame.kit().edits();
        probe.press_at(170.0f);
        for (const bool includeHeld : {false, true}) {
            CHECK_FALSE(session.number_press(includeHeld).has_value());
        }
        CHECK(session.holds_value());
        CHECK(session.track_held(probe.id) == track_hold::POINTER);
        CHECK(ImGui::GetKeyOwner(ImGuiKey_MouseWheelY) != ImGuiKeyOwner_NoOwner);
        CHECK(ImGui::GetMouseCursor() == ImGuiMouseCursor_ResizeEW);
        SUBCASE("released") {
            probe.point(170.0f, false);
            CHECK(probe.log.committed == 1);
        }
        SUBCASE("the scene changed under it") {
            session.release_held_value();
            probe.point(100.0f, true);
            CHECK(probe.value == 0.75);
            CHECK(probe.log.started == 1);
        }
        SUBCASE("the pointer's place is unknown") {
            ImGui::GetIO().AddMousePosEvent(-FLT_MAX, -FLT_MAX);
            probe.draw();
            CHECK(probe.value == 0.75);
            probe.point(170.0f, false);
        }
        CHECK_FALSE(session.holds_value());
        CHECK(session.track_held(probe.id) == track_hold::NONE);
    }

    TEST_CASE("rounded_number - a double keeps the digits a single would lose") {
        const fixed_text_metrics metrics;
        std::array<char, 64> buffer = {};
        const f32 room = metrics.measure(type_role::MONO, "00000000000").x;
        CHECK(rounded_number(123456789.26, room, metrics, buffer) == "123456789.3");
        CHECK(rounded_number(1234567.891, room, metrics, buffer) == "1234567.891");
    }

    TEST_CASE("number_field - beside a track of any size stands the value, close to a hundredth of the way") {
        struct sample {
            f64 minimum = 0.0;
            f64 maximum = 0.0;
        };
        const auto check = [](const sample &limits, auto zero) {
            using number = decltype(zero);
            CAPTURE(limits.minimum);
            CAPTURE(limits.maximum);
            track_probe<number> probe(static_cast<number>(limits.minimum));
            probe.props.minimum = limits.minimum;
            probe.props.maximum = limits.maximum;
            probe.bounds.max.x = probe.bounds.min.x + 220.0f;
            probe.draw();
            const f64 way = limits.maximum - limits.minimum;
            const f32 start = probe.painted(probe.line()).min.x;
            const f32 end = probe.painted(probe.line()).max.x;
            REQUIRE(end - start >= 40.0f);
            for (const f32 share : {0.07f, 0.31f, 0.5f, 0.69f, 0.93f}) {
                CAPTURE(share);
                wait(probe.draw);
                const f32 x = std::round(start + (end - start) * share);
                probe.press_at(x);
                const std::string held(probe.text());
                probe.point(x, false);
                probe.draw();
                const auto shown = parse_number(probe.text());
                REQUIRE(shown.has_value());
                CHECK(std::abs(*shown - static_cast<f64>(probe.value)) <= way * 0.01);
                CHECK(std::abs(*shown - (limits.minimum + way * static_cast<f64>(share))) <= way * 0.03);
                CHECK(probe.text() == held);
                // The track is still there, and where it was.
                CHECK(probe.painted(probe.line()).min.x == start);
            }
        };
        for (const sample &limits : {sample{0.0, 0.01}, {0.0, 0.001}, {0.0, 1e-6}, {-1e-6, 1e-6}, {0.0, 1e-30},
               {1000.0, 1001.0}, {0.0, 5000.0}, {0.0, 1e7}, {0.0, 1e8}, {-1e8, 1e8}, {-1e30, 1e30}}) {
            check(limits, 0.0f);
            check(limits, 0.0);
        }
    }

    TEST_CASE("number_field - the usual ranges start their tracks at one place, with every digit of a value") {
        for (const auto &[minimum, maximum] : {std::pair{0.0, 1.0}, {-1.0, 1.0}, {0.0, 0.1}, {1.0, 9.0}, {0.0, 100.0},
               {-180.0, 180.0}, {0.0, 5000.0}, {0.0, 1e6}}) {
            CAPTURE(minimum);
            CAPTURE(maximum);
            track_probe<f32> probe(static_cast<f32>(minimum));
            probe.props.minimum = minimum;
            probe.props.maximum = maximum;
            probe.draw();
            CHECK(std::abs(probe.painted(probe.line()).min.x - 80.0f) <= 1.0f);
        }
        // A script's own value has more digits than its track tells apart.
        track_probe<f32> third(0.001f / 3.0f);
        third.props.maximum = 0.001;
        third.draw();
        CHECK(third.text() == "0.000333");
        CHECK(third.count(third.line()) > 0);
        CHECK(third.value == 0.001f / 3.0f);
    }
}
