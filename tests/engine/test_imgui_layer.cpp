#include "conjure/testing/doctest.h"

#include "conjure/testing/recording_window.h"
#include "engine_test_support.h"

#include "conjure/core/platform_detect.h"
#include "conjure/core/types.h"
#include "conjure/engine/application.h"
#include "conjure/engine/engine_context.h"
#include "conjure/engine/imgui_layer.h"
#include "conjure/platform/event.h"
#include "conjure/platform/null_backend.h"
#include "conjure/platform/window.h"

#if defined(CONJURE_BUILD_EDITOR) && CONJURE_BUILD_EDITOR && defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/renderer/imgui_renderer.h"
    #include "conjure/renderer/renderer.h"
    #include "conjure/rhi/device.h"
    #include "conjure/rhi/native_window.h"
    #include "conjure/rhi/shader_library.h"
    #include "conjure/rhi/swapchain.h"
    #include "conjure/rhi/texture_format.h"
#endif

#if defined(CONJURE_BUILD_EDITOR) && CONJURE_BUILD_EDITOR
    #include <imgui.h>
#endif

#include <memory>
#include <string_view>
#include <vector>

// imgui_layer.h (docs/design/06_engine_loop.md 2.8, R9): the single ImGui context, opened at frame begin,
// closed at imgui_end, fed from the platform events. Editor builds only.

using namespace conjure;
using namespace conjure::engine;

#if defined(CONJURE_BUILD_EDITOR) && CONJURE_BUILD_EDITOR

TEST_SUITE("engine/imgui_layer") {

    TEST_CASE("imgui_layer - attach creates the context and detach destroys it") {
        application app(engine_test::make_desc(engine_test::inline_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        imgui_layer layer = {};
        CHECK(layer.context() == nullptr);
        CONJURE_REQUIRE_OK(layer.on_attach(app.context()));
        CHECK(layer.context() != nullptr);
        CHECK_FALSE(layer.is_frame_open());
        layer.on_detach(app.context());
        CHECK(layer.context() == nullptr);
        app.shutdown();
    }

    TEST_CASE("regression - #415 only a Debug build shows ImGui's programmer error for two widgets of one id") {
        application app(engine_test::make_desc(engine_test::inline_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        imgui_layer layer = {};
        CONJURE_REQUIRE_OK(layer.on_attach(app.context()));
        ImGui::SetCurrentContext(layer.context());
        CHECK(ImGui::GetIO().ConfigDebugHighlightIdConflicts == (CONJURE_DEBUG != 0));
        layer.on_detach(app.context());
        app.shutdown();
    }

    TEST_CASE("imgui_layer - a frame opens at frame begin and closes at imgui_end") {
        application app(engine_test::make_desc(engine_test::inline_config()));
        imgui_layer *layer = static_cast<imgui_layer *>(app.layers().push_overlay(std::make_unique<imgui_layer>()));
        CONJURE_REQUIRE_OK(app.initialise());
        REQUIRE(layer->context() != nullptr);
        CONJURE_REQUIRE_OK(app.step_frame());
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(layer->stats().framesBegun == 2);
        CHECK(layer->stats().framesRendered == 2);
        CHECK_FALSE(layer->is_frame_open());
        app.shutdown();
        CHECK(layer->context() == nullptr);
    }

    TEST_CASE("regression - a minimised window keeps ImGui's display size, so no window is moved into a corner") {
        application app(engine_test::make_desc(engine_test::inline_config()));
        imgui_layer *layer = static_cast<imgui_layer *>(app.layers().push_overlay(std::make_unique<imgui_layer>()));
        CONJURE_REQUIRE_OK(app.initialise());
        platform::null_backend *window = app.context().window->as_null();
        REQUIRE(window != nullptr);
        window->simulate_resize(1280, 720);
        CONJURE_REQUIRE_OK(app.step_frame());
        ImGui::SetCurrentContext(layer->context());
        CHECK(ImGui::GetIO().DisplaySize.x == doctest::Approx(1280.0f));
        CHECK(ImGui::GetIO().DisplaySize.y == doctest::Approx(720.0f));

        // Minimised: the window has no framebuffer. A frame laid out for a 1 x 1 display would clamp every
        // ImGui window to the top-left corner, and the windows would stay there after the restore.
        window->simulate_minimise(true);
        CONJURE_REQUIRE_OK(app.step_frame());
        CONJURE_REQUIRE_OK(app.step_frame());
        REQUIRE(app.context().window->is_minimised());
        CHECK(ImGui::GetIO().DisplaySize.x == doctest::Approx(1280.0f));
        CHECK(ImGui::GetIO().DisplaySize.y == doctest::Approx(720.0f));

        // Restored at another size: the display follows again.
        window->simulate_minimise(false);
        window->simulate_resize(1024, 600);
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(ImGui::GetIO().DisplaySize.x == doctest::Approx(1024.0f));
        CHECK(ImGui::GetIO().DisplaySize.y == doctest::Approx(600.0f));
        CHECK(layer->stats().framesBegun == layer->stats().framesRendered);
        app.shutdown();
    }

    TEST_CASE("imgui_layer - forwards input events and never consumes them without a capturing widget") {
        application app(engine_test::make_desc(engine_test::inline_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        imgui_layer layer = {};
        CONJURE_REQUIRE_OK(layer.on_attach(app.context()));
        layer.on_frame_begin(app.context());

        platform::key_event key = {};
        key.keyCode = platform::key::A;
        key.action = platform::button_action::PRESS;
        CHECK_FALSE(layer.on_event(app.context(), platform::event(key)));
        platform::mouse_move_event move = {};
        move.position = math::vec2(10.0f, 20.0f);
        CHECK_FALSE(layer.on_event(app.context(), platform::event(move)));
        platform::mouse_button_event button = {};
        button.button = platform::mouse_button::LEFT;
        button.action = platform::button_action::PRESS;
        CHECK_FALSE(layer.on_event(app.context(), platform::event(button)));
        platform::text_event text = {};
        text.codepoint = 'a';
        CHECK_FALSE(layer.on_event(app.context(), platform::event(text)));
        CHECK_FALSE(layer.on_event(app.context(), platform::event(platform::close_event{})));
        CHECK(layer.stats().eventsForwarded == 4);
        CHECK(layer.stats().eventsConsumed == 0);

        layer.on_imgui_end(app.context());
        CHECK(layer.stats().framesRendered == 1);
        layer.on_detach(app.context());
        app.shutdown();
    }

    TEST_CASE("imgui_layer - releases reach the engine while a widget captures the keyboard and the mouse") {
        application app(engine_test::make_desc(engine_test::inline_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        imgui_layer layer = {};
        CONJURE_REQUIRE_OK(layer.on_attach(app.context()));
        layer.on_frame_begin(app.context());

        // What NewFrame sets while a text field or a window under the cursor holds capture.
        ImGui::SetCurrentContext(layer.context());
        ImGui::GetIO().WantCaptureKeyboard = true;
        ImGui::GetIO().WantCaptureMouse = true;

        platform::key_event key = {};
        key.keyCode = platform::key::A;
        key.action = platform::button_action::PRESS;
        CHECK(layer.on_event(app.context(), platform::event(key)));
        key.action = platform::button_action::REPEAT;
        CHECK(layer.on_event(app.context(), platform::event(key)));
        key.action = platform::button_action::RELEASE;
        CHECK_FALSE(layer.on_event(app.context(), platform::event(key)));

        platform::mouse_button_event button = {};
        button.button = platform::mouse_button::LEFT;
        button.action = platform::button_action::PRESS;
        CHECK(layer.on_event(app.context(), platform::event(button)));
        button.action = platform::button_action::RELEASE;
        CHECK_FALSE(layer.on_event(app.context(), platform::event(button)));
        CHECK(layer.stats().eventsConsumed == 3);

        layer.on_imgui_end(app.context());
        layer.on_detach(app.context());
        app.shutdown();
    }

    namespace {

        // What ImGui had applied when one frame opened.
        struct frame_input {
                bool onTarget = false;       // the pointer was over the probe's button
                bool down = false;           // the left button was down
                bool wheeled = false;        // a wheel step was applied
                bool pointerValid = false;   // the pointer was inside the window
        };

        // One ImGui frame of a window holding a single button that allows overlap, as the editor's tabs, rows and
        // pictures do: such an item takes a press only when the pointer hovered it in the frame before.
        struct overlap_probe {
                application app;
                imgui_layer layer = {};
                int clicks = 0;
                bool ctrlAtClick = false;
                platform::key_modifier_flags modifiers = platform::key_modifier_flags::NONE;
                std::vector<frame_input> seen = {};

                overlap_probe() :
                    app(engine_test::make_desc(engine_test::inline_config())) {
                    CONJURE_REQUIRE_OK(app.initialise());
                    CONJURE_REQUIRE_OK(layer.on_attach(app.context()));
                }

                ~overlap_probe() {
                    layer.on_detach(app.context());
                    app.shutdown();
                }

                void frame() {
                    layer.on_frame_begin(app.context());
                    const ImGuiIO &io = ImGui::GetIO();
                    frame_input input = {};
                    input.onTarget = io.MousePos.x >= 20.0f && io.MousePos.x < 120.0f && io.MousePos.y >= 20.0f &&
                      io.MousePos.y < 60.0f;
                    input.down = io.MouseDown[0];
                    input.wheeled = io.MouseWheel > 0.0f;
                    input.pointerValid = ImGui::IsMousePosValid();
                    seen.push_back(input);

                    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
                    ImGui::SetNextWindowSize(ImVec2(300.0f, 200.0f));
                    ImGui::Begin("probe", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove);
                    ImGui::SetCursorPos(ImVec2(20.0f, 20.0f));
                    ImGui::SetNextItemAllowOverlap();
                    if (ImGui::Button("target", ImVec2(100.0f, 40.0f))) {
                        ++clicks;
                        ctrlAtClick = io.KeyCtrl;
                    }
                    ImGui::End();
                    layer.on_imgui_end(app.context());
                }

                void frames(usize count) {
                    for (usize index = 0; index < count; ++index) {
                        frame();
                    }
                }

                // The first frame from `from` on whose input matches, or seen.size() when none does.
                template<typename predicate>
                [[nodiscard]] usize first_frame(usize from, predicate matches) const {
                    for (usize index = from; index < seen.size(); ++index) {
                        if (matches(seen[index])) {
                            return index;
                        }
                    }
                    return seen.size();
                }

                void move(f32 x, f32 y) {
                    platform::mouse_move_event event = {};
                    event.position = math::vec2(x, y);
                    (void) layer.on_event(app.context(), platform::event(event));
                }

                void button(platform::button_action action) {
                    platform::mouse_button_event event = {};
                    event.button = platform::mouse_button::LEFT;
                    event.action = action;
                    event.modifiers = modifiers;
                    (void) layer.on_event(app.context(), platform::event(event));
                }

                void ctrl(platform::button_action action) {
                    platform::key_event event = {};
                    event.keyCode = platform::key::LEFT_CONTROL;
                    event.action = action;
                    event.modifiers = action == platform::button_action::RELEASE ? platform::key_modifier_flags::NONE :
                      platform::key_modifier_flags::CONTROL;
                    modifiers = event.modifiers;
                    (void) layer.on_event(app.context(), platform::event(event));
                }

                void scroll(f32 y) {
                    platform::mouse_scroll_event event = {};
                    event.offset = math::vec2(0.0f, y);
                    (void) layer.on_event(app.context(), platform::event(event));
                }

                void leave() {
                    platform::cursor_enter_event event = {};
                    event.entered = false;
                    (void) layer.on_event(app.context(), platform::event(event));
                }

                [[nodiscard]] bool mouse_down() const {
                    return ImGui::GetIO().MouseDown[0];
                }
        };

        [[nodiscard]] bool on_target(const frame_input &input) {
            return input.onTarget;
        }

        [[nodiscard]] bool button_down(const frame_input &input) {
            return input.down;
        }

        [[nodiscard]] bool wheeled(const frame_input &input) {
            return input.wheeled;
        }
    }

    TEST_CASE("regression - #375 the next click clears a remapped key's stale modifier before the press lands") {
        overlap_probe probe;
        probe.frame();
        probe.move(50.0f, 40.0f);
        probe.frame();

        // X11 with Caps Lock mapped to Control reports Control as it was just before the release. No other key
        // event arrives before the unmodified click. Its press must already see the corrected state.
        platform::key_event release = {};
        release.keyCode = platform::key::CAPS_LOCK;
        release.action = platform::button_action::RELEASE;
        release.modifiers = platform::key_modifier_flags::CONTROL;
        (void) probe.layer.on_event(probe.app.context(), platform::event(release));
        probe.frame();
        const ImGuiIO &io = ImGui::GetIO();
        REQUIRE(io.KeyMods == (io.ConfigMacOSXBehaviors ? ImGuiMod_Super : ImGuiMod_Ctrl));
        probe.button(platform::button_action::PRESS);
        probe.frame();
        CHECK(probe.mouse_down());
        CHECK(io.KeyMods == ImGuiMod_None);
        probe.button(platform::button_action::RELEASE);
        probe.frame();
        CHECK(probe.clicks == 1);
        CHECK_FALSE(probe.ctrlAtClick);
    }

    TEST_CASE("regression - #375 a plain click after AltGr or swapped Alt and Super uses no stale modifiers") {
        overlap_probe probe;
        probe.frame();
        probe.move(50.0f, 40.0f);
        probe.frame();
        const ImGuiIO &io = ImGui::GetIO();
        platform::key_event release = {};
        release.action = platform::button_action::RELEASE;
        ImGuiKeyChord stale = ImGuiMod_None;
        SUBCASE("AltGr reported as Control and Alt") {
            // event_modifiers clears the physical Right Alt key's own Alt bit, leaving Control.
            release.keyCode = platform::key::RIGHT_ALT;
            release.modifiers = platform::key_modifier_flags::CONTROL;
            stale = io.ConfigMacOSXBehaviors ? ImGuiMod_Super : ImGuiMod_Ctrl;
        }
        SUBCASE("Super mapped to Alt") {
            release.keyCode = platform::key::LEFT_SUPER;
            release.modifiers = platform::key_modifier_flags::ALT;
            stale = ImGuiMod_Alt;
        }
        SUBCASE("Alt mapped to Super") {
            release.keyCode = platform::key::LEFT_ALT;
            release.modifiers = platform::key_modifier_flags::SUPER;
            stale = io.ConfigMacOSXBehaviors ? ImGuiMod_Ctrl : ImGuiMod_Super;
        }
        (void) probe.layer.on_event(probe.app.context(), platform::event(release));
        probe.frame();
        REQUIRE(io.KeyMods == stale);
        probe.button(platform::button_action::PRESS);
        probe.button(platform::button_action::RELEASE);
        probe.frame();
        CHECK(probe.mouse_down());
        CHECK(io.KeyMods == ImGuiMod_None);
        probe.frame();
        CHECK_FALSE(probe.mouse_down());
        CHECK(io.KeyMods == ImGuiMod_None);
        CHECK(probe.clicks == 1);
    }

    TEST_CASE("regression - #375 a held press and its release each carry their own modifier snapshot") {
        overlap_probe probe;
        probe.frame();
        const ImGuiIO &io = ImGui::GetIO();
        // One pump. The pointer jump holds the press for a hover frame, then the release follows a frame later.
        probe.move(50.0f, 40.0f);
        probe.modifiers = platform::key_modifier_flags::SHIFT | platform::key_modifier_flags::SUPER;
        probe.button(platform::button_action::PRESS);
        probe.modifiers = platform::key_modifier_flags::ALT | platform::key_modifier_flags::CONTROL;
        probe.button(platform::button_action::RELEASE);
        probe.frame();
        CHECK_FALSE(probe.mouse_down());
        CHECK(io.KeyMods == ImGuiMod_None);
        probe.frame();
        CHECK(probe.mouse_down());
        CHECK(io.KeyMods == (ImGuiMod_Shift | (io.ConfigMacOSXBehaviors ? ImGuiMod_Ctrl : ImGuiMod_Super)));
        probe.frame();
        CHECK_FALSE(probe.mouse_down());
        CHECK(io.KeyMods == (ImGuiMod_Alt | (io.ConfigMacOSXBehaviors ? ImGuiMod_Super : ImGuiMod_Ctrl)));
        CHECK(probe.clicks == 1);
    }

    TEST_CASE("regression - #265 a press that arrives with a pointer jump lands one frame later on an overlap item") {
        overlap_probe probe;
        probe.frame();

        // The pointer jumps onto the item and presses in the same pump: the press waits for the hover frame.
        probe.move(50.0f, 40.0f);
        probe.button(platform::button_action::PRESS);
        probe.frame();
        CHECK_FALSE(probe.mouse_down());
        probe.button(platform::button_action::RELEASE);
        probe.frame();
        CHECK(probe.mouse_down());
        probe.frame();
        CHECK_FALSE(probe.mouse_down());
        CHECK(probe.clicks == 1);
    }

    TEST_CASE("regression - #265 a press with no pointer jump before it is not delayed") {
        overlap_probe probe;
        probe.frame();
        probe.move(50.0f, 40.0f);
        probe.frame();

        probe.button(platform::button_action::PRESS);
        probe.frame();
        CHECK(probe.mouse_down());
        probe.button(platform::button_action::RELEASE);
        probe.frame();
        CHECK_FALSE(probe.mouse_down());
        CHECK(probe.clicks == 1);

        // A move to where the pointer already is does not count as a jump.
        probe.move(50.0f, 40.0f);
        probe.button(platform::button_action::PRESS);
        probe.frame();
        CHECK(probe.mouse_down());
    }

    TEST_CASE("regression - #265 a press and its release in one pump lose no click and keep their order") {
        overlap_probe probe;
        probe.frame();

        probe.move(50.0f, 40.0f);
        probe.button(platform::button_action::PRESS);
        probe.button(platform::button_action::RELEASE);
        probe.frame();
        CHECK_FALSE(probe.mouse_down());
        CHECK(probe.clicks == 0);
        probe.frame();
        CHECK(probe.mouse_down());
        probe.frame();
        CHECK_FALSE(probe.mouse_down());
        CHECK(probe.clicks == 1);
        probe.frame();
        CHECK(probe.clicks == 1);
    }

    TEST_CASE("regression - #265 a jump behind a release in the same pump still gets its hover frame") {
        overlap_probe probe;
        probe.frame();
        probe.move(200.0f, 150.0f);
        probe.frame();
        probe.button(platform::button_action::PRESS);
        probe.frame();
        REQUIRE(probe.mouse_down());

        // One pump: the release of the press off the item, a jump onto the item and a click there. ImGui keeps the
        // jump queued for a frame behind the release, so the press must wait for the frame after the one that
        // applies it.
        const usize from = probe.seen.size();
        probe.button(platform::button_action::RELEASE);
        probe.move(50.0f, 40.0f);
        probe.button(platform::button_action::PRESS);
        probe.button(platform::button_action::RELEASE);
        probe.frames(6);
        const usize hover = probe.first_frame(from, on_target);
        const usize press = probe.first_frame(from, button_down);
        CHECK(press < probe.seen.size());
        CHECK(hover < press);
        CHECK(probe.clicks == 1);
    }

    TEST_CASE("regression - #265 a jump behind a key change in the same pump still gets its hover frame") {
        overlap_probe probe;
        probe.frame();
        probe.move(200.0f, 150.0f);
        probe.frame();

        // Ctrl goes down in the pump that jumps and clicks: ImGui keeps the jump queued behind the key change.
        const usize from = probe.seen.size();
        probe.ctrl(platform::button_action::PRESS);
        probe.move(50.0f, 40.0f);
        probe.button(platform::button_action::PRESS);
        probe.button(platform::button_action::RELEASE);
        probe.frames(6);
        const usize hover = probe.first_frame(from, on_target);
        const usize press = probe.first_frame(from, button_down);
        CHECK(press < probe.seen.size());
        CHECK(hover < press);
        CHECK(probe.clicks == 1);
        CHECK(probe.ctrlAtClick);
    }

    TEST_CASE("regression - #265 a key released behind a held click reaches ImGui after the click") {
        overlap_probe probe;
        probe.frame();

        // A Ctrl+click from a remote desktop: every event in one pump. Ctrl's release must not overtake the click.
        probe.ctrl(platform::button_action::PRESS);
        probe.move(50.0f, 40.0f);
        probe.button(platform::button_action::PRESS);
        probe.button(platform::button_action::RELEASE);
        probe.ctrl(platform::button_action::RELEASE);
        probe.frames(8);
        CHECK(probe.clicks == 1);
        CHECK(probe.ctrlAtClick);
        CHECK_FALSE(ImGui::GetIO().KeyCtrl);
    }

    TEST_CASE("regression - #265 a wheel step and a leave behind a held press keep their order") {
        overlap_probe probe;
        probe.frame();

        const usize from = probe.seen.size();
        probe.move(50.0f, 40.0f);
        probe.button(platform::button_action::PRESS);
        probe.scroll(1.0f);
        probe.leave();
        probe.frames(6);
        const usize hover = probe.first_frame(from, on_target);
        const usize press = probe.first_frame(from, button_down);
        const usize wheel = probe.first_frame(from, wheeled);
        CHECK(hover < press);
        CHECK(press < wheel);
        CHECK(wheel < probe.seen.size());
        CHECK_FALSE(probe.seen.back().pointerValid);
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    TEST_CASE("imgui_layer - attach declares the renderer's ImGui backend in the context it creates") {
        // The renderer and its ImGui backend start before any layer attaches, so the backend found no context
        // to declare its name and RendererHasVtxOffset in; the layer has it do so as soon as the context exists.
        REQUIRE_FALSE(engine_test::shader_directory().empty());
        rhi::device_desc deviceDesc = {};
        deviceDesc.backend = rhi::graphics_backend::NULL_DEVICE;
        core::result<std::unique_ptr<rhi::device>> device = rhi::device::create(deviceDesc);
        CONJURE_REQUIRE_OK(device);
        core::result<std::unique_ptr<rhi::shader_library>> shaders =
          rhi::shader_library::open(*device.value(), engine_test::shader_directory());
        CONJURE_REQUIRE_OK(shaders);
        rhi::swapchain_desc swapchainDesc = {};
        swapchainDesc.width = 320;
        swapchainDesc.height = 180;
        swapchainDesc.format = rhi::texture_format::RGBA8_UNORM;
        core::result<std::unique_ptr<rhi::swapchain>> swapchain =
          rhi::swapchain::create(*device.value(), rhi::native_window(), swapchainDesc);
        CONJURE_REQUIRE_OK(swapchain);
        renderer::renderer_desc rendererDesc = {};
        rendererDesc.device = device.value().get();
        rendererDesc.swapchain = swapchain.value().get();
        rendererDesc.shaders = shaders.value().get();
        rendererDesc.cascadeResolution = 256;
        rendererDesc.atlasResolution = 256;
        rendererDesc.enableImGui = true;
        REQUIRE(ImGui::GetCurrentContext() == nullptr);
        core::result<std::unique_ptr<renderer::renderer>> created = renderer::renderer::create(rendererDesc);
        CONJURE_REQUIRE_OK(created);
        REQUIRE(created.value()->imgui() != nullptr);

        engine_context context = {};
        context.renderer = created.value().get();
        imgui_layer layer = {};
        CONJURE_REQUIRE_OK(layer.on_attach(context));
        REQUIRE(ImGui::GetCurrentContext() == layer.context());
        REQUIRE(ImGui::GetIO().BackendRendererName != nullptr);
        CHECK(std::string_view(ImGui::GetIO().BackendRendererName) == "conjure_renderer");
        CHECK((ImGui::GetIO().BackendFlags & ImGuiBackendFlags_RendererHasVtxOffset) != 0);
        CHECK(std::string_view(ImGui::GetIO().BackendPlatformName) == "conjure_engine");

        // A frame of the layer reaches the renderer, which draws it into the RGBA8_UNORM back buffer. Without a
        // window the layer keeps the display size it is given.
        ImGui::GetIO().DisplaySize = ImVec2(320.0f, 180.0f);
        layer.on_frame_begin(context);
        ImGui::SetNextWindowPos(ImVec2(10.0f, 10.0f));
        ImGui::SetNextWindowSize(ImVec2(120.0f, 80.0f));
        ImGui::Begin("probe");
        ImGui::Text("drawn");
        ImGui::End();
        layer.on_imgui_end(context);
        CONJURE_REQUIRE_OK(created.value()->render(renderer::render_scene()));
        CHECK(created.value()->imgui()->stats().drawCalls >= 1);

        layer.on_detach(context);
        created.value().reset();
    }

    TEST_CASE("imgui_layer - without a renderer the context declares no renderer backend") {
        application app(engine_test::make_desc(engine_test::inline_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        REQUIRE(app.context().renderer == nullptr);
        imgui_layer layer = {};
        CONJURE_REQUIRE_OK(layer.on_attach(app.context()));
        CHECK(ImGui::GetIO().BackendRendererName == nullptr);
        CHECK((ImGui::GetIO().BackendFlags & ImGuiBackendFlags_RendererHasVtxOffset) == 0);
        layer.on_detach(app.context());
        app.shutdown();
    }
#endif

    TEST_CASE("imgui_key_of - each platform key's ImGui key, none for UNKNOWN and the keys ImGui lacks") {
        using platform::key;
        CHECK(imgui_key_of(key::A) == ImGuiKey_A);
        CHECK(imgui_key_of(key::Z) == ImGuiKey_Z);
        CHECK(imgui_key_of(key::NUM_0) == ImGuiKey_0);
        CHECK(imgui_key_of(key::NUM_9) == ImGuiKey_9);
        CHECK(imgui_key_of(key::F1) == ImGuiKey_F1);
        CHECK(imgui_key_of(key::F5) == ImGuiKey_F5);
        CHECK(imgui_key_of(key::F24) == ImGuiKey_F24);
        CHECK(imgui_key_of(key::KP_0) == ImGuiKey_Keypad0);
        CHECK(imgui_key_of(key::KP_ENTER) == ImGuiKey_KeypadEnter);
        CHECK(imgui_key_of(key::ESCAPE) == ImGuiKey_Escape);
        CHECK(imgui_key_of(key::ENTER) == ImGuiKey_Enter);
        CHECK(imgui_key_of(key::DEL) == ImGuiKey_Delete);
        CHECK(imgui_key_of(key::SPACE) == ImGuiKey_Space);
        CHECK(imgui_key_of(key::LEFT_CONTROL) == ImGuiKey_LeftCtrl);
        CHECK(imgui_key_of(key::MENU) == ImGuiKey_Menu);
        CHECK(imgui_key_of(key::UNKNOWN) == ImGuiKey_None);
        CHECK(imgui_key_of(key::F25) == ImGuiKey_None);
        CHECK(imgui_key_of(static_cast<key>(500)) == ImGuiKey_None);
    }

    TEST_CASE("imgui_layer - cursor changes reach the window once and respect the game's cursor mode") {
        using platform::cursor_mode;
        using platform::cursor_shape;
        application app(engine_test::make_desc(engine_test::inline_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        platform::null_backend &inner = CONJURE_REQUIRE_NOT_NULL(app.context().window->as_null());
        testing::recording_window window(inner);
        engine_context context = app.context();
        context.window = &window;
        imgui_layer layer = {};
        CONJURE_REQUIRE_OK(layer.on_attach(context));
        ImGuiIO &io = ImGui::GetIO();
        CHECK((io.BackendFlags & ImGuiBackendFlags_HasMouseCursors) != 0);
        const auto frame = [&context, &layer, &window](ImGuiMouseCursor cursor, cursor_shape expected) {
            layer.on_frame_begin(context);
            ImGui::SetMouseCursor(cursor);
            layer.on_imgui_end(context);
            CHECK(window.current_cursor_shape() == expected);
        };

        frame(ImGuiMouseCursor_ResizeEW, cursor_shape::RESIZE_EW);
        frame(ImGuiMouseCursor_ResizeEW, cursor_shape::RESIZE_EW);
        CHECK(window.mCursorShapes == std::vector<cursor_shape>{cursor_shape::RESIZE_EW});
        frame(ImGuiMouseCursor_ResizeNS, cursor_shape::RESIZE_NS);
        frame(ImGuiMouseCursor_ResizeNESW, cursor_shape::RESIZE_NESW);
        frame(ImGuiMouseCursor_ResizeNWSE, cursor_shape::RESIZE_NWSE);
        frame(ImGuiMouseCursor_ResizeAll, cursor_shape::RESIZE_ALL);
        frame(ImGuiMouseCursor_Hand, cursor_shape::POINTING_HAND);
        frame(ImGuiMouseCursor_Wait, cursor_shape::ARROW);
        frame(ImGuiMouseCursor_NotAllowed, cursor_shape::NOT_ALLOWED);
        frame(ImGuiMouseCursor_Progress, cursor_shape::ARROW);
        frame(ImGuiMouseCursor_None, cursor_shape::NONE);
        CHECK(window.current_cursor_mode() == cursor_mode::NORMAL);
        frame(ImGuiMouseCursor_Arrow, cursor_shape::ARROW);
        frame(ImGuiMouseCursor_TextInput, cursor_shape::I_BEAM);
        CHECK(window.mCursorShapes.size() == 12);   // one per change, none for the repeated RESIZE_EW

        // Hidden and disabled pointers are the game's: the layer sends nothing.
        window.clear();
        for (const cursor_mode mode : {cursor_mode::DISABLED, cursor_mode::HIDDEN}) {
            CONJURE_REQUIRE_OK(window.set_cursor_mode(mode));
            frame(ImGuiMouseCursor_None, cursor_shape::I_BEAM);
            frame(ImGuiMouseCursor_Arrow, cursor_shape::I_BEAM);
            CHECK(window.current_cursor_mode() == mode);
        }
        CHECK(window.mCursorShapes.empty());

        // A captured pointer stays visible, so the layer keeps its shape current, and where ImGui asks for no
        // cursor it shows the arrow instead of hiding the pointer the game chose to show.
        CONJURE_REQUIRE_OK(window.set_cursor_mode(cursor_mode::CAPTURED));
        frame(ImGuiMouseCursor_None, cursor_shape::ARROW);
        frame(ImGuiMouseCursor_Arrow, cursor_shape::ARROW);
        frame(ImGuiMouseCursor_TextInput, cursor_shape::I_BEAM);
        CHECK(window.current_cursor_mode() == cursor_mode::CAPTURED);
        CHECK(window.mCursorShapes == std::vector<cursor_shape>{cursor_shape::ARROW, cursor_shape::I_BEAM});

        CONJURE_REQUIRE_OK(window.set_cursor_mode(cursor_mode::NORMAL));
        window.clear();
        io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
        frame(ImGuiMouseCursor_None, cursor_shape::I_BEAM);
        CHECK(window.mCursorShapes.empty());
        io.ConfigFlags &= ~ImGuiConfigFlags_NoMouseCursorChange;
        io.MouseDrawCursor = true;
        frame(ImGuiMouseCursor_Arrow, cursor_shape::NONE);
        SUBCASE("the game hides the cursor before the layer is removed") {
            CONJURE_REQUIRE_OK(window.set_cursor_mode(cursor_mode::HIDDEN));
            layer.on_detach(context);
            CHECK(window.current_cursor_mode() == cursor_mode::HIDDEN);
            CONJURE_REQUIRE_OK(window.set_cursor_mode(cursor_mode::NORMAL));
        }
        SUBCASE("the cursor stays in normal mode") {
            layer.on_detach(context);
        }
        CHECK(window.current_cursor_shape() == cursor_shape::ARROW);
        app.shutdown();
    }

    TEST_CASE("imgui_layer - a hidden, held pointer of the game stays where the game took it") {
        // DISABLED reports positions that are nowhere on the screen: a click of the game would land in the panel they
        // happen to be over.
        application app(engine_test::make_desc(engine_test::inline_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        platform::window &window = CONJURE_REQUIRE_NOT_NULL(app.context().window);
        imgui_layer layer = {};
        CONJURE_REQUIRE_OK(layer.on_attach(app.context()));
        const ImGuiIO &io = ImGui::GetIO();
        const auto frame = [&](bool wantsMouse) {
            layer.on_frame_begin(app.context());
            layer.on_imgui_end(app.context());
            ImGui::GetIO().WantCaptureMouse = wantsMouse;
        };
        const auto move = [&](f32 x) {
            return layer.on_event(app.context(), platform::mouse_move_event{.position = math::vec2(x, 20.0f)});
        };
        const auto button = [&](platform::button_action action) {
            platform::mouse_button_event event = {};
            event.button = platform::mouse_button::LEFT;
            event.action = action;
            return layer.on_event(app.context(), event);
        };
        const auto scroll = [&]() {
            return layer.on_event(app.context(), platform::mouse_scroll_event{.offset = math::vec2(0.0f, 1.0f)});
        };
        frame(false);
        CHECK_FALSE(move(10.0f));
        CHECK_FALSE(button(platform::button_action::PRESS));
        frame(false);
        frame(false);
        REQUIRE(io.MousePos.x == 10.0f);
        REQUIRE(io.MouseDown[0]);

        // The game takes the pointer on that press: nothing of the mouse but the release reaches ImGui, all of it the
        // engine.
        CONJURE_REQUIRE_OK(window.set_cursor_mode(platform::cursor_mode::DISABLED));
        const u64 forwarded = layer.stats().eventsForwarded;
        CHECK_FALSE(move(900.0f));
        CHECK_FALSE(button(platform::button_action::RELEASE));
        frame(false);
        CHECK_FALSE(button(platform::button_action::PRESS));
        CHECK_FALSE(scroll());
        frame(false);
        CHECK(io.MousePos.x == 10.0f);
        CHECK_FALSE(io.MouseDown[0]);
        CHECK(layer.stats().eventsForwarded == forwarded + 1);
        // Its keys still do: the shortcuts are the way out.
        platform::key_event key = {};
        key.keyCode = platform::key::F5;
        key.action = platform::button_action::PRESS;
        CHECK_FALSE(layer.on_event(app.context(), key));
        frame(false);
        CHECK(ImGui::IsKeyDown(ImGuiKey_F5));
        // A key the host claims stops here, though the engine has the keyboard; its release goes on.
        layer.set_key_claim([](const platform::key_event &pressed) { return pressed.keyCode == platform::key::F5; });
        CHECK(layer.on_event(app.context(), key));
        key.action = platform::button_action::RELEASE;
        CHECK_FALSE(layer.on_event(app.context(), key));
        frame(false);
        CHECK_FALSE(ImGui::IsKeyDown(ImGuiKey_F5));
        key.keyCode = platform::key::W;
        key.action = platform::button_action::PRESS;
        CHECK_FALSE(layer.on_event(app.context(), key));
        frame(false);
        layer.set_key_claim({});

        // Where the mouse is not the game's, and once the pointer is let go, ImGui gets everything again.
        SUBCASE("ImGui wants the mouse") {
            frame(true);
            CHECK(move(300.0f));
            CHECK(button(platform::button_action::PRESS));
        }
        SUBCASE("the pointer shows again") {
            CONJURE_REQUIRE_OK(window.set_cursor_mode(platform::cursor_mode::NORMAL));
            CHECK_FALSE(move(300.0f));
            CHECK_FALSE(button(platform::button_action::PRESS));
        }
        SUBCASE("a captured pointer is on the screen") {
            CONJURE_REQUIRE_OK(window.set_cursor_mode(platform::cursor_mode::CAPTURED));
            CHECK_FALSE(move(300.0f));
            CHECK_FALSE(button(platform::button_action::PRESS));
        }
        frame(false);
        frame(false);
        CHECK(io.MousePos.x == 300.0f);
        CHECK(io.MouseDown[0]);
        layer.on_detach(app.context());
        app.shutdown();
    }

    TEST_CASE("imgui_layer - a game that captures the pointer after Play gets the arrow, not the editor's hand") {
        using platform::cursor_mode;
        using platform::cursor_shape;
        application app(engine_test::make_desc(engine_test::inline_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        platform::null_backend &inner = CONJURE_REQUIRE_NOT_NULL(app.context().window->as_null());
        testing::recording_window window(inner);
        engine_context context = app.context();
        context.window = &window;
        imgui_layer layer = {};
        CONJURE_REQUIRE_OK(layer.on_attach(context));
        const auto frame = [&context, &layer](ImGuiMouseCursor cursor) {
            layer.on_frame_begin(context);
            ImGui::SetMouseCursor(cursor);
            layer.on_imgui_end(context);
        };

        // Clicking Play: the toolbar's toggle asks for the hand, which reaches the window at the end of the frame.
        frame(ImGuiMouseCursor_Hand);
        CHECK(window.current_cursor_shape() == cursor_shape::POINTING_HAND);
        // The game captures the pointer as it starts (input_set_cursor_mode applies to the editor's window).
        CONJURE_REQUIRE_OK(window.set_cursor_mode(cursor_mode::CAPTURED));
        // The pointer moves over the game picture, where ImGui asks for the arrow.
        frame(ImGuiMouseCursor_Arrow);
        CHECK(window.current_cursor_mode() == cursor_mode::CAPTURED);
        CHECK(window.current_cursor_shape() == cursor_shape::ARROW);
        CHECK(window.mCursorShapes == std::vector<cursor_shape>{cursor_shape::POINTING_HAND, cursor_shape::ARROW});

        SUBCASE("the layer is removed while the pointer is captured over a hand") {
            frame(ImGuiMouseCursor_Hand);
            CHECK(window.current_cursor_shape() == cursor_shape::POINTING_HAND);
            layer.on_detach(context);
            CHECK(window.current_cursor_shape() == cursor_shape::ARROW);
            CHECK(window.current_cursor_mode() == cursor_mode::CAPTURED);
        }
        SUBCASE("play stops and the panel puts the mode back to normal") {
            CONJURE_REQUIRE_OK(window.set_cursor_mode(cursor_mode::NORMAL));
            frame(ImGuiMouseCursor_Arrow);
            CHECK(window.current_cursor_shape() == cursor_shape::ARROW);
            CHECK(window.mCursorShapes.size() == 2);
            layer.on_detach(context);
        }
        app.shutdown();
    }

    TEST_CASE("imgui_layer - the clipboard round-trips through the null window") {
        application app(engine_test::make_desc(engine_test::inline_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        imgui_layer layer = {};
        CONJURE_REQUIRE_OK(layer.on_attach(app.context()));
        layer.set_clipboard_text("copied");
        CHECK(std::string_view(layer.clipboard_text()) == "copied");
        const core::result<std::string> windowText = app.context().window->clipboard_text();
        CONJURE_REQUIRE_OK(windowText);
        CHECK(windowText.value() == "copied");
        layer.on_detach(app.context());
        app.shutdown();
    }
}

#endif
