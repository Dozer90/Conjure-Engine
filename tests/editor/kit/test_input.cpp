#include "conjure/testing/doctest.h"

#include "kit/support/kit_test_support.h"

#include "conjure/core/math.h"
#include "conjure/core/types.h"
#include "conjure/editor/kit/input.h"
#include "conjure/platform/key.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <array>
#include <cmath>
#include <limits>
#include <optional>

// input.h (docs/design/04b_editor_widget_kit.md 3.16.4): the pointer and the keyboard of the current ImGui frame, read
// without ImGui, and the neutral answers without a context, which code running before a frame may ask for.

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::kit;

namespace {
    using platform::key;
    using platform::key_modifier_flags;

    /// <summary>
    /// One frame of the kit test window whose body records what 'probe' answers.
    /// </summary>
    template <typename ProbeType>
    auto probe_frame(kit_test::kit_test_frame &frame, ProbeType &&probe) {
        decltype(probe()) answer = {};
        (void) frame.frame([&] {
            answer = probe();
        });
        return answer;
    }
}

TEST_SUITE("editor/kit/input") {
    TEST_CASE("mouse_button - every button has a name") {
        CHECK(to_string(mouse_button::LEFT) == "left");
        CHECK(to_string(mouse_button::RIGHT) == "right");
        CHECK(to_string(mouse_button::MIDDLE) == "middle");
        CHECK(to_string(static_cast<mouse_button>(7)).empty());
    }

    TEST_CASE("capture_input - a held drag keeps both wheel axes out of window scrolling") {
        kit_test::kit_test_frame frame;
        (void) frame.frame([] { capture_input(); });
        ImGui::GetIO().AddMouseWheelEvent(1.0f, -2.0f);
        (void) frame.frame([] {
            CHECK(ImGui::GetKeyOwner(ImGuiKey_MouseWheelX) != ImGuiKeyOwner_NoOwner);
            CHECK(ImGui::GetKeyOwner(ImGuiKey_MouseWheelY) != ImGuiKeyOwner_NoOwner);
            CHECK(mouse_wheel() == -2.0f);
        });
    }

    TEST_CASE("frame_is_open - only between NewFrame and Render with a built atlas, never without a context") {
        {
            ImGuiContext *previous = ImGui::GetCurrentContext();
            ImGui::SetCurrentContext(nullptr);
            CHECK_FALSE(frame_is_open());
            ImGui::SetCurrentContext(previous);
        }
        kit_test::kit_test_frame frame;
        // A context, between frames.
        REQUIRE(ImGui::GetCurrentContext() != nullptr);
        CHECK_FALSE(frame_is_open());
        bool inside = false;
        bool unbuilt = true;
        (void) frame.frame([&] {
            inside = frame_is_open();
            // The atlas is what the frame draws its text with: one that is not built (a rebuild pending) closes it.
            ImFontAtlas &atlas = *ImGui::GetIO().Fonts;
            REQUIRE(atlas.IsBuilt());
            atlas.TexReady = false;
            unbuilt = frame_is_open();
            atlas.TexReady = true;
        });
        CHECK(inside);
        CHECK_FALSE(unbuilt);
        // After Render, between frames again.
        CHECK_FALSE(frame_is_open());
        // A frame begun and ended without Render (EndFrame alone) closes it too.
        frame.scope().begin_frame();
        CHECK(frame_is_open());
        ImGui::EndFrame();
        CHECK_FALSE(frame_is_open());
        // Render after EndFrame only builds the draw data, as ImGui allows.
        frame.scope().end_frame();
        CHECK_FALSE(frame_is_open());
    }

    TEST_CASE("input - without an ImGui context every answer is the neutral one") {
        ImGuiContext *previous = ImGui::GetCurrentContext();
        ImGui::SetCurrentContext(nullptr);
        CHECK(frame_is_open() == false);
        CHECK_FALSE(mouse_position().has_value());
        CHECK(mouse_delta() == math::vec2(0.0f, 0.0f));
        CHECK(mouse_wheel() == 0.0f);
        for (const mouse_button button : {mouse_button::LEFT, mouse_button::RIGHT, mouse_button::MIDDLE}) {
            CHECK_FALSE(mouse_down(button));
            CHECK_FALSE(mouse_clicked(button));
            CHECK_FALSE(mouse_dragging(button));
        }
        CHECK(modifiers_held() == key_modifier_flags::NONE);
        CHECK_FALSE(key_pressed(key::F, true));
        CHECK_FALSE(key_chord_pressed(key::W));
        CHECK_FALSE(text_input_active());
        CHECK_FALSE(window_focused());
        CHECK_FALSE(window_hovered());
        CHECK_FALSE(window_takes_drop());
        CHECK(framebuffer_scale() == math::vec2(1.0f, 1.0f));
        ImGui::SetCurrentContext(previous);
    }

    TEST_CASE("input - the pointer's place, its move, the wheel and each button's down, click and drag") {
        kit_test::kit_test_frame frame;
        // Before the platform reported a position the pointer is nowhere.
        CHECK_FALSE(probe_frame(frame, [] { return mouse_position(); }).has_value());
        frame.set_mouse(math::vec2(100.0f, 80.0f), false);
        const std::optional<math::vec2> placed = probe_frame(frame, [] { return mouse_position(); });
        CHECK(placed == std::optional<math::vec2>(math::vec2(100.0f, 80.0f)));
        frame.set_mouse(math::vec2(130.0f, 60.0f), false);
        CHECK(probe_frame(frame, [] { return mouse_delta(); }) == math::vec2(30.0f, -20.0f));
        CHECK(probe_frame(frame, [] { return mouse_delta(); }) == math::vec2(0.0f, 0.0f));

        ImGui::GetIO().AddMouseWheelEvent(0.0f, -2.0f);
        CHECK(probe_frame(frame, [] { return mouse_wheel(); }) == -2.0f);
        CHECK(probe_frame(frame, [] { return mouse_wheel(); }) == 0.0f);

        const std::array<std::pair<mouse_button, ImGuiMouseButton>, 3> buttons = {{
            {mouse_button::LEFT, ImGuiMouseButton_Left},
            {mouse_button::RIGHT, ImGuiMouseButton_Right},
            {mouse_button::MIDDLE, ImGuiMouseButton_Middle},
        }};
        for (const auto &[button, imguiButton] : buttons) {
            CAPTURE(to_string(button));
            frame.set_mouse(math::vec2(130.0f, 60.0f), false);
            (void) probe_frame(frame, [] { return 0; });
            ImGui::GetIO().AddMouseButtonEvent(imguiButton, true);
            const auto down = probe_frame(frame, [button] {
                return std::array<bool, 3>{mouse_down(button), mouse_clicked(button), mouse_dragging(button)};
            });
            CHECK(down == std::array<bool, 3>{true, true, false});
            // Held, not clicked again; past the drag threshold it drags.
            ImGui::GetIO().AddMousePosEvent(160.0f, 60.0f);
            const auto dragged = probe_frame(frame, [button] {
                return std::array<bool, 3>{mouse_down(button), mouse_clicked(button), mouse_dragging(button)};
            });
            CHECK(dragged == std::array<bool, 3>{true, false, true});
            // The other buttons know nothing of it.
            for (const auto &[other, otherImgui] : buttons) {
                if (other != button) {
                    CHECK_FALSE(probe_frame(frame, [other] { return mouse_down(other) || mouse_dragging(other); }));
                }
            }
            ImGui::GetIO().AddMouseButtonEvent(imguiButton, false);
            const auto released = probe_frame(frame, [button] {
                return std::array<bool, 3>{mouse_down(button), mouse_clicked(button), mouse_dragging(button)};
            });
            CHECK(released == std::array<bool, 3>{false, false, false});
        }
    }

    TEST_CASE("input - asset placement sees each release on exactly one frame") {
        kit_test::kit_test_frame frame;
        const auto released = [] { return mouse_released(mouse_button::LEFT); };
        frame.set_mouse(math::vec2(20.0f, 30.0f), false);
        CHECK_FALSE(probe_frame(frame, released));
        frame.set_mouse(math::vec2(20.0f, 30.0f), true);
        CHECK_FALSE(probe_frame(frame, released));
        frame.set_mouse(math::vec2(50.0f, 60.0f), true);
        CHECK_FALSE(probe_frame(frame, released));
        frame.set_mouse(math::vec2(50.0f, 60.0f), false);
        CHECK(probe_frame(frame, released));
        CHECK_FALSE(probe_frame(frame, released));
    }

    TEST_CASE("input - held keys include non-repeat frames and Scene motion uses real frame seconds") {
        CHECK_FALSE(key_down(key::W));
        CHECK(frame_seconds() == 0.0f);
        kit_test::kit_test_frame frame;
        (void) probe_frame(frame, [] { return 0; });
        ImGui::GetIO().AddKeyEvent(ImGuiKey_W, true);
        CHECK(probe_frame(frame, [] { return key_down(key::W); }));
        CHECK(probe_frame(frame, [] { return key_down(key::W) && !key_pressed(key::W); }));
        CHECK(probe_frame(frame, [] { return frame_seconds(); }) == ImGui::GetIO().DeltaTime);
        ImGui::GetIO().AddKeyEvent(ImGuiKey_W, false);
        CHECK_FALSE(probe_frame(frame, [] { return key_down(key::W) || key_down(key::UNKNOWN); }));
    }

    TEST_CASE("input - the modifiers held, a key pressed with or without repeat, and an exact chord") {
        kit_test::kit_test_frame frame;
        (void) probe_frame(frame, [] { return 0; });
        CHECK(probe_frame(frame, [] { return modifiers_held(); }) == key_modifier_flags::NONE);
        ImGuiIO &io = ImGui::GetIO();
        io.AddKeyEvent(ImGuiMod_Ctrl, true);
        io.AddKeyEvent(ImGuiMod_Shift, true);
        CHECK(probe_frame(frame, [] { return modifiers_held(); }) ==
          (key_modifier_flags::CONTROL | key_modifier_flags::SHIFT));
        io.AddKeyEvent(ImGuiMod_Shift, false);
        io.AddKeyEvent(ImGuiMod_Alt, true);
        io.AddKeyEvent(ImGuiMod_Super, true);
        CHECK(probe_frame(frame, [] { return modifiers_held(); }) ==
          (key_modifier_flags::CONTROL | key_modifier_flags::ALT | key_modifier_flags::SUPER));
        // With Ctrl held, E is no plain chord but is Ctrl+E, and a press whatever the modifiers.
        io.AddKeyEvent(ImGuiMod_Alt, false);
        io.AddKeyEvent(ImGuiMod_Super, false);
        io.AddKeyEvent(ImGuiKey_E, true);
        const auto withCtrl = probe_frame(frame, [] {
            return std::array<bool, 3>{
              key_chord_pressed(key::E),
              key_chord_pressed(key::E, key_modifier_flags::CONTROL),
              key_pressed(key::E),
            };
        });
        CHECK(withCtrl == std::array<bool, 3>{false, true, true});
        io.AddKeyEvent(ImGuiKey_E, false);
        io.AddKeyEvent(ImGuiMod_Ctrl, false);
        (void) probe_frame(frame, [] { return 0; });
        CHECK(probe_frame(frame, [] { return modifiers_held(); }) == key_modifier_flags::NONE);

        // A plain W: the chord in the frame it went down, never again while held; caps lock is no modifier.
        io.AddKeyEvent(ImGuiKey_W, true);
        const auto first = probe_frame(frame, [] {
            return std::array<bool, 3>{
              key_chord_pressed(key::W),
              key_chord_pressed(key::W, key_modifier_flags::CAPS_LOCK | key_modifier_flags::NUM_LOCK),
              key_pressed(key::W),
            };
        });
        CHECK(first == std::array<bool, 3>{true, true, true});
        // Held for half a second: past ImGui's repeat delay a repeating press comes again, a plain press never.
        bool repeated = false;
        bool pressedAgain = false;
        bool chordAgain = false;
        for (int index = 0; index < 30; ++index) {
            const auto held = probe_frame(frame, [] {
                return std::array<bool, 3>{key_pressed(key::W, true), key_pressed(key::W), key_chord_pressed(key::W)};
            });
            repeated = repeated || held[0];
            pressedAgain = pressedAgain || held[1];
            chordAgain = chordAgain || held[2];
        }
        CHECK(repeated);
        CHECK_FALSE(pressedAgain);
        CHECK_FALSE(chordAgain);
        io.AddKeyEvent(ImGuiKey_W, false);
        (void) probe_frame(frame, [] { return 0; });
        // A key ImGui has no key for answers false.
        CHECK_FALSE(probe_frame(frame, [] { return key_pressed(key::UNKNOWN) || key_chord_pressed(key::UNKNOWN); }));
    }

    TEST_CASE("input - a text field that has the keyboard makes text input active") {
        kit_test::kit_test_frame frame;
        std::array<char, 16> text = {};
        bool focus = false;
        const auto field_frame = [&] {
            bool active = false;
            (void) frame.frame([&] {
                active = text_input_active();
                if (focus) {
                    ImGui::SetKeyboardFocusHere();
                }
                ImGui::InputText("##text", text.data(), text.size());
            });
            focus = false;
            return active;
        };
        CHECK_FALSE(field_frame());
        focus = true;
        for (int index = 0; index < 4; ++index) {
            (void) field_frame();
        }
        CHECK(field_frame());
        ImGui::ClearActiveID();
        (void) field_frame();
        CHECK_FALSE(field_frame());
    }

    TEST_CASE("input - the window is hovered and focused, a window over it takes both, between frames neither") {
        kit_test::kit_test_frame frame;
        bool coverIt = false;
        const auto state = [&] {
            std::array<bool, 2> answer = {};
            (void) frame.frame([&] {
                answer = {window_hovered(), window_focused()};
            });
            return answer;
        };
        frame.set_mouse(math::vec2(200.0f, 200.0f), false);
        (void) state();
        focus_window();     // outside a window: nothing
        ImGui::SetWindowFocus("Kit");
        CHECK(state() == std::array<bool, 2>{true, true});
        // Off the display: still focused, no longer hovered.
        frame.set_mouse(math::vec2(-50.0f, -50.0f), false);
        CHECK(state() == std::array<bool, 2>{false, true});
        // Another window over the pointer, with the focus.
        frame.set_mouse(math::vec2(200.0f, 200.0f), false);
        coverIt = true;
        const auto covered = [&] {
            std::array<bool, 2> answer = {};
            frame.scope().begin_frame();
            frame.kit().begin_frame();
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
            ImGui::SetNextWindowSize(ImVec2(800.0f, 600.0f));
            (void) ImGui::Begin("Kit", nullptr, ImGuiWindowFlags_NoDecoration);
            answer = {window_hovered(), window_focused()};
            ImGui::End();
            if (coverIt) {
                ImGui::SetNextWindowPos(ImVec2(100.0f, 100.0f));
                ImGui::SetNextWindowSize(ImVec2(300.0f, 300.0f));
                ImGui::SetNextWindowFocus();
                (void) ImGui::Begin("Cover", nullptr, ImGuiWindowFlags_NoDecoration);
                ImGui::End();
            }
            (void) frame.kit().end_frame();
            frame.scope().end_frame();
            return answer;
        };
        (void) covered();
        CHECK(covered() == std::array<bool, 2>{false, false});
        // Between frames there is no current window.
        CHECK_FALSE(window_hovered());
        CHECK_FALSE(window_focused());
    }

    TEST_CASE("window_hovered_for_context_press - only a non-modal popup may block the uncovered window") {
        ImGuiContext *previous = ImGui::GetCurrentContext();
        ImGui::SetCurrentContext(nullptr);
        CHECK_FALSE(window_hovered_for_context_press());
        ImGui::SetCurrentContext(previous);

        kit_test::kit_test_frame frame;
        frame.set_mouse(math::vec2(200.0f), false);
        (void) probe_frame(frame, [] { return 0; });
        CHECK(probe_frame(frame, [] { return window_hovered_for_context_press(); }));
        CHECK_FALSE(window_hovered_for_context_press());

        SUBCASE("an uncovered point beside a menu and a point on its row") {
            math::vec2 row(0.0f);
            const auto draw = [&](bool open) {
                return probe_frame(frame, [&] {
                    if (open) {
                        ImGui::OpenPopup("menu");
                    }
                    ImGui::SetNextWindowPos(ImVec2(400.0f, 100.0f));
                    if (ImGui::BeginPopup("menu")) {
                        (void) ImGui::MenuItem("Duplicate");
                        const ImVec2 low = ImGui::GetItemRectMin();
                        const ImVec2 high = ImGui::GetItemRectMax();
                        row = math::vec2(low.x + high.x, low.y + high.y) * 0.5f;
                        ImGui::EndPopup();
                    }
                    return std::array<bool, 3>{
                      window_hovered(), window_hovered_for_context_press(), window_takes_drop(),
                    };
                });
            };
            (void) draw(true);
            (void) draw(false);
            CHECK(draw(false) == std::array<bool, 3>{false, true, false});
            REQUIRE(row.x > 400.0f);
            frame.set_mouse(row, false);
            // window_hovered() counts the windows inside, and the menu this window opened is one of them.
            CHECK(draw(false) == std::array<bool, 3>{true, false, false});
        }
        SUBCASE("an active item") {
            CHECK_FALSE(probe_frame(frame, [] {
                ImGui::SetActiveID(ImGui::GetID("field"), ImGui::GetCurrentWindow());
                const bool hovered = window_hovered_for_context_press();
                ImGui::ClearActiveID();
                return hovered;
            }));
        }
        SUBCASE("a window covering the point") {
            const auto draw = [&] {
                return probe_frame(frame, [] {
                    ImGui::SetNextWindowPos(ImVec2(100.0f, 100.0f));
                    ImGui::SetNextWindowSize(ImVec2(300.0f, 300.0f));
                    (void) ImGui::Begin("Cover", nullptr, ImGuiWindowFlags_NoDecoration);
                    ImGui::End();
                    return window_hovered_for_context_press();
                });
            };
            (void) draw();
            CHECK_FALSE(draw());
        }
        SUBCASE("a child window holds the pointer instead of its parent") {
            const auto draw = [&] {
                return probe_frame(frame, [] {
                    (void) ImGui::BeginChild("child", ImVec2(400.0f, 400.0f));
                    ImGui::EndChild();
                    return std::array<bool, 2>{window_hovered(), window_hovered_for_context_press()};
                });
            };
            (void) draw();
            CHECK(draw() == std::array<bool, 2>{true, false});
        }
        SUBCASE("a modal blocks even the window under the pointer") {
            const auto draw = [&](bool open) {
                return probe_frame(frame, [&] {
                    if (open) {
                        ImGui::OpenPopup("question");
                    }
                    ImGui::SetNextWindowPos(ImVec2(100.0f, 100.0f));
                    ImGui::SetNextWindowSize(ImVec2(300.0f, 300.0f));
                    std::array<bool, 2> answer = {};
                    if (ImGui::BeginPopupModal("question")) {
                        answer = {window_hovered(), window_hovered_for_context_press()};
                        ImGui::EndPopup();
                    }
                    return answer;
                });
            };
            (void) draw(true);
            (void) draw(false);
            CHECK(draw(false) == std::array<bool, 2>{true, false});
        }
    }

    TEST_CASE("input - window_takes_drop: an active field elsewhere does not block a drop, an open popup does") {
        kit_test::kit_test_frame frame;
        frame.set_mouse(math::vec2(200.0f, 200.0f), false);
        (void) probe_frame(frame, [] { return 0; });
        CHECK(probe_frame(frame, [] { return window_takes_drop(); }));
        // An item still active (a text field being edited) keeps window_hovered away, not the drop.
        const std::array<bool, 2> active = probe_frame(frame, [] {
            ImGui::SetActiveID(ImGui::GetID("field"), ImGui::GetCurrentWindow());
            const std::array<bool, 2> answer = {window_hovered(), window_takes_drop()};
            ImGui::ClearActiveID();
            return answer;
        });
        CHECK(active == std::array<bool, 2>{false, true});
        // Any open popup (a menu, a context menu, a dialog) takes the drop away.
        const bool withPopup = probe_frame(frame, [] {
            ImGui::OpenPopup("menu");
            const bool answer = window_takes_drop();
            if (ImGui::BeginPopup("menu")) {
                ImGui::CloseCurrentPopup();
                ImGui::EndPopup();
            }
            return answer;
        });
        CHECK_FALSE(withPopup);
        CHECK(probe_frame(frame, [] { return window_takes_drop(); }));
        // Off the window, and between frames.
        frame.set_mouse(math::vec2(-50.0f, -50.0f), false);
        CHECK_FALSE(probe_frame(frame, [] { return window_takes_drop(); }));
        CHECK_FALSE(window_takes_drop());
    }

    TEST_CASE("framebuffer_scale - ImGui's framebuffer scale, one that is not a positive number counting as 1") {
        kit_test::kit_test_frame frame;
        ImGuiIO &io = ImGui::GetIO();
        io.DisplayFramebufferScale = ImVec2(2.0f, 1.5f);
        CHECK(framebuffer_scale() == math::vec2(2.0f, 1.5f));
        io.DisplayFramebufferScale = ImVec2(0.0f, std::numeric_limits<f32>::quiet_NaN());
        CHECK(framebuffer_scale() == math::vec2(1.0f, 1.0f));
        io.DisplayFramebufferScale = ImVec2(-2.0f, std::numeric_limits<f32>::infinity());
        CHECK(framebuffer_scale() == math::vec2(1.0f, 1.0f));
        io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
    }

    TEST_CASE("input - leave_input_to_engine leaves the next frame's mouse and keyboard unclaimed, each on its own") {
        // Without a context: nothing, and no assert.
        {
            ImGuiContext *previous = ImGui::GetCurrentContext();
            ImGui::SetCurrentContext(nullptr);
            leave_input_to_engine(true, true);
            ImGui::SetCurrentContext(previous);
        }
        kit_test::kit_test_frame frame;
        ImGuiIO &io = ImGui::GetIO();
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        frame.set_mouse(math::vec2(200.0f, 200.0f), false);
        (void) frame.frame([] {});
        ImGui::SetWindowFocus("Kit");
        (void) frame.frame([] {});
        // The window under the pointer, with the focus: ImGui claims both.
        REQUIRE(io.WantCaptureMouse);
        REQUIRE(io.WantCaptureKeyboard);

        // ImGui reads an ask as the next frame begins: the asking frame still claims, the one after does not.
        (void) frame.frame([] {
            leave_input_to_engine(true, false);
        });
        CHECK(io.WantCaptureMouse);
        (void) frame.frame([] {});
        CHECK_FALSE(io.WantCaptureMouse);
        CHECK(io.WantCaptureKeyboard);

        (void) frame.frame([] {
            leave_input_to_engine(false, true);
        });
        // The frame before did not ask for the mouse: ImGui claims it again.
        CHECK(io.WantCaptureMouse);
        (void) frame.frame([] {});
        CHECK(io.WantCaptureMouse);
        CHECK_FALSE(io.WantCaptureKeyboard);

        // Neither asked for: both claimed again; asking for neither changes nothing.
        (void) frame.frame([] {
            leave_input_to_engine(false, false);
        });
        (void) frame.frame([] {});
        CHECK(io.WantCaptureMouse);
        CHECK(io.WantCaptureKeyboard);
        io.ConfigFlags &= ~ImGuiConfigFlags_NavEnableKeyboard;
    }
}
