#include "conjure/testing/doctest.h"

#include "conjure/testing/temp_directory.h"

#include "editor_test_support.h"

#include "game_ui/hud_test_support.h"
#include "editor/kit/typography.h"
#include "editor/ui/ui_common.h"
#include "kit/support/kit_test_support.h"
#include "kit/text/bundled_font_support.h"
#include "ui/draw_test_support.h"
#include "ui/picture_test_support.h"

#include "conjure/core/json/document.h"
#include "conjure/core/math.h"
#include "conjure/editor/kit/controls.h"
#include "conjure/editor/kit/kit_context.h"
#include "conjure/editor/kit/record.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/theme.h"
#include "conjure/editor/theme_library.h"
#include "conjure/editor/ui/imgui_frame_scope.h"
#include "conjure/editor/ui/panels/game_panel.h"
#include "conjure/editor/ui/panels/viewport_panel.h"
#include "conjure/editor/user_settings.h"
#include "conjure/engine/application.h"
#include "conjure/engine/aspect_ratio.h"
#include "conjure/engine/engine_context.h"
#include "conjure/engine/imgui_layer.h"
#include "conjure/engine/layer.h"
#include "conjure/engine/layer_stack.h"
#include "conjure/engine/ui_event_router.h"
#include "conjure/platform/button_action.h"
#include "conjure/platform/event.h"
#include "conjure/platform/input.h"
#include "conjure/platform/input_state.h"
#include "conjure/platform/key.h"
#include "conjure/platform/mouse_button.h"
#include "conjure/platform/null_backend.h"
#include "conjure/platform/window.h"
#include "conjure/ui/ui_runtime.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "editor/core/scene_view.h"

    #include "conjure/assets/asset_manager.h"
    #include "conjure/core/image.h"
    #include "conjure/testing/test_environment.h"
    #include "conjure/ui/draw_data.h"
    #include "conjure/ui/ui_document.h"

    #include "conjure/editor/editor_error.h"
    #include "conjure/editor/protocol/protocol_message.h"
    #include "conjure/editor/screenshot_service.h"
    #include "conjure/renderer/render_scene.h"
    #include "conjure/renderer/render_target.h"
    #include "conjure/renderer/renderer.h"
    #include "conjure/rhi/texture_format.h"
#endif

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    #include "conjure/scripting/native_api.h"
    #include "conjure/scripting/script_runtime.h"
#endif

#include <imgui.h>
#include <imgui_internal.h>

#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// game_panel.h (docs/design/04_editor.md 3.10, 3.14): the game camera in a target of its own, the message when
// there is none, the input the game gets while playing, the GAME surface it hands the game UI while playing
// (docs/design/19_ui_system.md 14.8, 6.5), and the place of its view after the Scene panel's.

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::ui;

namespace {
    // Below the real ImGui layer. Count the events that reach the game's side of the stack, before
    // the game's own button can consume the press. A second press alone need not emit a second click.
    class game_panel_input_layer final : public engine::layer {
        private:
            editor_context &mEditor;

        public:
            game_panel mPanel = {};
            bool mCovered = false;
            bool mPopup = false;
            u32 mMoves = 0;
            u32 mPresses = 0;
            u32 mReleases = 0;
            math::vec2 mPointer = math::vec2(0.0f);
            math::vec2 mPressedAt = math::vec2(0.0f);

        public:
            explicit game_panel_input_layer(editor_context &editor) :
                layer("game input"),
                mEditor(editor) {}

        public:
            bool on_event(engine::engine_context &, const platform::event &event) override {
                if (const auto *move = platform::event_as<platform::mouse_move_event>(event); move != nullptr) {
                    ++mMoves;
                    mPointer = move->position;
                }
                if (const auto *button = platform::event_as<platform::mouse_button_event>(event); button != nullptr) {
                    if (button->action == platform::button_action::PRESS) {
                        ++mPresses;
                        mPressedAt = mPointer;
                    } else if (button->action == platform::button_action::RELEASE) {
                        ++mReleases;
                    }
                }
                return false;
            }

            void on_imgui(engine::engine_context &) override {
                mPanel.update(mEditor);
                {
                    const editor_test::kit_frame frame(mEditor);
                    ImGui::SetNextWindowPos(ImVec2(60.0f, 80.0f), ImGuiCond_Always);
                    ImGui::SetNextWindowSize(ImVec2(480.0f, 300.0f), ImGuiCond_Always);
                    mPanel.draw(mEditor);
                }
                ImGui::SetNextWindowPos(ImVec2(mCovered ? 80.0f : 560.0f, 80.0f), ImGuiCond_Always);
                ImGui::SetNextWindowSize(ImVec2(220.0f, 300.0f), ImGuiCond_Always);
                ImGui::Begin("Other");
                if (mPopup) {
                    ImGui::OpenPopup("Menu");
                    if (ImGui::BeginPopup("Menu")) {
                        ImGui::EndPopup();
                    }
                    mPopup = false;
                }
                ImGui::End();
            }
    };

    /// <summary>
    /// One frame of the panel in a window pinned at the top left of the display, 'size' large; 'other' also draws
    /// a window over the rest of the display, so the cursor can be over a window that is not the panel's.
    /// </summary>
    void draw_pinned(
      editor_context &context,
      game_panel &panel,
      imgui_frame_scope &scope,
      const math::vec2 &size = math::vec2(800.0f, 600.0f),
      bool other = false
    ) {
        panel.update(context);
        scope.begin_frame();
        {
            const editor_test::kit_frame kitFrame(context);
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
            ImGui::SetNextWindowSize(ImVec2(size.x, size.y), ImGuiCond_Always);
            panel.draw(context);
        }
        if (other) {
            ImGui::SetNextWindowPos(ImVec2(size.x, 0.0f), ImGuiCond_Always);
            ImGui::SetNextWindowSize(ImVec2(800.0f - size.x, 600.0f), ImGuiCond_Always);
            ImGui::Begin("Other");
            ImGui::TextUnformatted("another panel");
            ImGui::End();
        }
        scope.end_frame();
    }

    /// <summary>
    /// One frame of the panel in a window at 'origin', 'size' large, as the workspace runs it: update(), then the
    /// draw.
    /// </summary>
    void draw_placed(
      editor_context &context,
      game_panel &panel,
      imgui_frame_scope &scope,
      const math::vec2 &origin,
      const math::vec2 &size
    ) {
        panel.update(context);
        scope.begin_frame();
        {
            const editor_test::kit_frame kitFrame(context);
            ImGui::SetNextWindowPos(ImVec2(origin.x, origin.y), ImGuiCond_Always);
            ImGui::SetNextWindowSize(ImVec2(size.x, size.y), ImGuiCond_Always);
            panel.draw(context);
        }
        scope.end_frame();
    }

    /// <summary>
    /// The GAME surface the application holds (engine::application::current_game_ui_surface).
    /// </summary>
    [[nodiscard]] engine::game_ui_surface game_surface(editor_context &context) {
        const engine::application *app = context.engine_context().app;
        REQUIRE(app != nullptr);
        return app->current_game_ui_surface();
    }

    /// <summary>
    /// True when 'actual' is 'expected' within a hundredth of a pixel on both axes.
    /// </summary>
    [[nodiscard]] bool same_point(const math::vec2 &actual, const math::vec2 &expected) {
        return glm::length(actual - expected) <= 0.01f;
    }

    /// <summary>
    /// The body the picture fills, as ImGui laid out the panel's window: from where its layout started (under the
    /// tab's line, a flush panel has no padding) to the far corner of its content region.
    /// </summary>
    [[nodiscard]] math::rect body_rect(const game_panel &panel) {
        const ImGuiWindow *window = ImGui::FindWindowByName(std::string(panel.window_name()).c_str());
        REQUIRE(window != nullptr);
        const ImVec2 start = window->DC.CursorStartPos;
        const ImVec2 end = window->ContentRegionRect.Max;
        return math::rect{math::vec2(start.x, start.y), math::vec2(end.x, end.y)};
    }

    /// <summary>
    /// True when the panel's window drew the picture's own texture (game_panel::shown_texture) with vertices spanning
    /// exactly the picture's rectangle, as AddImage over it does.
    /// </summary>
    [[nodiscard]] bool draws_picture(const game_panel &panel) {
        const ImGuiWindow *window = ImGui::FindWindowByName(std::string(panel.window_name()).c_str());
        const u64 texture = panel.shown_texture();
        if (window == nullptr || texture == 0) {
            return false;
        }
        const math::vec2 min = panel.rect_min();
        const math::vec2 max = panel.rect_min() + panel.rect_size();
        for (const ImDrawCmd &command : window->DrawList->CmdBuffer) {
            if (command.ElemCount == 0 || static_cast<u64>(command.GetTexID()) != texture) {
                continue;
            }
            math::vec2 low(1.0e9f);
            math::vec2 high(-1.0e9f);
            for (u32 element = 0; element < command.ElemCount; ++element) {
                const ImDrawIdx index = window->DrawList->IdxBuffer[static_cast<int>(command.IdxOffset + element)];
                const ImDrawVert &vertex = window->DrawList->VtxBuffer[static_cast<int>(command.VtxOffset + index)];
                low = glm::min(low, math::vec2(vertex.pos.x, vertex.pos.y));
                high = glm::max(high, math::vec2(vertex.pos.x, vertex.pos.y));
            }
            if (glm::length(low - min) <= 0.5f && glm::length(high - max) <= 0.5f) {
                return true;
            }
        }
        return false;
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    // Measure in the real layer callback between SYNC and EXTRACT. Drawing before pump() would give the
    // earlier UI update the new size and miss the strip on the very first frame.
    class game_resize_layer final : public engine::layer {
        private:
            editor_context &mEditor;
            imgui_frame_scope &mScope;

        public:
            game_panel mPanel = {};
            math::vec2 mSize = {384.0f, 280.0f};
            u32 mMoves = 0;
            u32 mUpdates = 0;
            u32 mDraws = 0;
            conjure::ui::runtime_counters mSync = {};
            text::glyph_pool_stats mGlyphs = {};
            math::urect mViewport = {};

        public:
            game_resize_layer(editor_context &editor, imgui_frame_scope &scope) :
                layer("resize Game"),
                mEditor(editor),
                mScope(scope) {}

        public:
            bool on_event(engine::engine_context &, const platform::event &event) override {
                if (platform::event_as<platform::mouse_move_event>(event) != nullptr) {
                    ++mMoves;
                }
                return false;
            }

            void on_update(engine::engine_context &) override {
                ++mUpdates;
            }

            void on_imgui(engine::engine_context &context) override {
                ++mDraws;
                const auto &runtime = CONJURE_REQUIRE_NOT_NULL(context.ui);
                mSync = runtime.counters();
                mGlyphs = runtime.glyph_pool().stats();
                mViewport = CONJURE_REQUIRE_NOT_NULL(runtime.draw_data_of(conjure::ui::GAME_CONTEXT)).viewport;
                draw_placed(mEditor, mPanel, mScope, math::vec2(0.0f), mSize);
            }
    };

    void check_game_growth(bool camera, f32 scale, bool readPixels) {
        constexpr std::string_view SETTINGS = R"("ui":{"registry":"assets://ui/game.uiregistry.json",
          "default_font":"engine://fonts/inter/inter.font.json"})";
        constexpr std::string_view HUD = R"({"format":"conjure.ui","version":1,"kind":"SCREEN",
          "nextNodeId":3,"nextMemberId":2,"contract":{"name":"ResizeHud","properties":[
          {"id":1,"name":"Score","kind":"INT","direction":"in","default":0}],"events":[]},
          "root":{"id":1,"type":"panel","colour":[1,0,0,1],"children":[
            {"id":2,"type":"label","text":"Score","size":96,"layout":{"pivot":[0,0],
              "x":{"anchor":0,"position":20,"size":{"mode":"FIT"}},"y":{"anchor":0,"position":20}}}]},
          "bindings":[{"node":2,"prop":"text","source":"Score","convert":[{"fmt":"Score {0, number}"}]}],
          "routes":[]})";
        auto options = editor_test::offscreen_options(SETTINGS);
        if (readPixels) {
            options.engineArguments = {"--software-adapter", "--gpu-validation", "off"};
        }
        editor_test::headless_editor editor(options);
        editor_test::add_hud(editor, HUD);
        editor_context &context = editor.context();
        if (camera) {
            const auto cameraId = editor.create_entity("Main");
            (void) editor.ok("component.add", core::json::object({{"entity", cameraId}, {"type", "camera"}}));
        }
        (void) editor.ok("play.start");
        editor_test::show_hud(editor);
        auto &drawing = CONJURE_REQUIRE_NOT_NULL(context.renderer());
        auto &runtime = CONJURE_REQUIRE_NOT_NULL(context.engine_context().ui);
        auto &manager = CONJURE_REQUIRE_NOT_NULL(context.engine_context().assets);
        const auto id = manager.find("assets://ui/hud.ui.json");
        REQUIRE(id.has_value());
        const auto held = manager.load_blocking(*id, assets::blocking_load_warning::EXPECTED);
        CONJURE_REQUIRE_OK(held);
        const auto &document = CONJURE_REQUIRE_NOT_NULL(held->get<conjure::ui::ui_document>());
        const auto hud = runtime.find_registered(conjure::ui::GAME_CONTEXT, editor_test::HUD_INSTANCE);
        REQUIRE(hud.is_valid());

        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        ImGui::GetIO().DisplayFramebufferScale = ImVec2(scale, scale);
        auto probe = std::make_unique<game_resize_layer>(context, scope);
        auto &game = *probe;
        context.engine().layers().push_layer(std::move(probe));
        editor.pump(4);
        const auto old = game_surface(context);
        REQUIRE(old.pictureTarget != 0);
        REQUIRE(game.mPanel.status() == (camera ? game_view_status::CAMERA : game_view_status::NO_CAMERA));

        const auto check_frame = [&]() {
            const auto surface = game_surface(context);
            REQUIRE(surface.pictureTarget == old.pictureTarget);
            const math::vec2 logical = game.mPanel.rect_size();
            const math::uvec2 pixels(
              static_cast<u32>(std::lround(logical.x * scale)), static_cast<u32>(std::lround(logical.y * scale))
            );
            REQUIRE(surface.surfaceSize == math::vec2(pixels));
            const auto target = renderer::render_target_id::from_u64(surface.pictureTarget);
            REQUIRE(CONJURE_REQUIRE_NOT_NULL(drawing.get_render_target(target)).size() == pixels);
            const auto &paint = CONJURE_REQUIRE_NOT_NULL(runtime.draw_data_of(conjure::ui::GAME_CONTEXT));
            CHECK(paint.viewport == math::urect{.width = pixels.x, .height = pixels.y});
            REQUIRE_FALSE(paint.commands.empty());
            CHECK(paint.commands.front().clip == math::rect{math::vec2(0.0f), surface.surfaceSize});
            REQUIRE(paint.vertices.size() >= 4);
            CHECK(paint.vertices[2].position == surface.surfaceSize);
            CHECK(drawing.stats().uiListsDrawn == 1);
            CHECK(drawing.stats().uiOnlyViews == (camera ? 0u : 1u));
            if (readPixels) {
                const auto image = drawing.read_back(target);
                CONJURE_REQUIRE_OK(image);
                REQUIRE(image->width() == pixels.x);
                REQUIRE(image->height() == pixels.y);
                const auto red = [](core::rgba8 pixel) {
                    CHECK(pixel.r > 240);
                    CHECK(pixel.g < 16);
                    CHECK(pixel.b < 16);
                };
                red(image->pixel(pixels.x - 1, pixels.y / 2));
                red(image->pixel(pixels.x / 2, pixels.y - 1));
                red(image->pixel(pixels.x - 1, pixels.y - 1));
            }
        };
        const auto before = runtime.counters();
        const u32 updates = game.mUpdates;
        const u32 moves = game.mMoves;
        const u32 draws = game.mDraws;
        auto &window = CONJURE_REQUIRE_NOT_NULL(context.engine_context().window);
        auto &events = CONJURE_REQUIRE_NOT_NULL(window.as_null());
        events.push_event(platform::mouse_move_event{.position = {80.0f, 100.0f}});
        CONJURE_REQUIRE_OK(runtime.set_value(hud, document.contract_hash(), 0, conjure::ui::value_view::of_int(7)));
        game.mSize = {712.0f, 504.0f};
        editor.pump(1);

        const auto grown = game_surface(context);
        REQUIRE(grown.surfaceSize.x > old.surfaceSize.x);
        REQUIRE(grown.surfaceSize.y > old.surfaceSize.y);
        CHECK(math::vec2(game.mViewport.width, game.mViewport.height) == old.surfaceSize);
        CHECK(game.mMoves == moves + 1);
        CHECK(game.mUpdates == updates + 1);
        CHECK(game.mDraws == draws + 1);
        // One move, update, score publication and binding. The only repeat work is one layout and paint.
        const auto &after = runtime.counters();
        CHECK(after.instancesPublished == before.instancesPublished + 1);
        CHECK(after.changesPublished == before.changesPublished + 1);
        CHECK(after.bindingsEvaluated == before.bindingsEvaluated + 1);
        CHECK(after.occurrencesQueued == game.mSync.occurrencesQueued);
        CHECK(after.layoutsRun == game.mSync.layoutsRun + 1);
        CHECK(after.paintsRun == game.mSync.paintsRun + 1);
        CHECK(runtime.glyph_pool().stats() == game.mGlyphs);
        check_frame();
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        const auto &block = CONJURE_REQUIRE_NOT_NULL(context.scripting()).frame_block();
        CHECK(math::vec2(block.screen_width, block.screen_height) == old.surfaceSize);
#endif
        editor.pump(1);
#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        CHECK(math::vec2(block.screen_width, block.screen_height) == grown.surfaceSize);
#endif
        CHECK(after.paintsRun == game.mSync.paintsRun);
        (void) editor.ok("play.pause");
        game.mSize = {400.0f, 320.0f};
        editor.pump(1);
        const auto smaller = game_surface(context);
        REQUIRE(smaller.surfaceSize.x < grown.surfaceSize.x);
        check_frame();
        game.mSize = {600.0f, 440.0f};
        editor.pump(1);
        REQUIRE(game_surface(context).surfaceSize.x > smaller.surfaceSize.x);
        check_frame();
        context.engine().layers().pop(game);
        editor.pump(1);
        (void) editor.ok("play.stop");
    }
#endif
}

TEST_SUITE("editor/ui/panels/game_panel") {
    TEST_CASE("game_panel - Show on Play says that the choice lasts only for this session") {
        editor_test::headless_editor editor = {};
        const testing::temp_directory directory = {};
        REQUIRE(std::filesystem::create_directories(directory.file(USER_SETTINGS_FILE_NAME)));
        editor.context().set_user_config_directory(directory.path());
        editor.context().set_keeps_column_widths(true);
        game_panel panel = {};
        panel.toggle_show_on_play(editor.context());
        CHECK(editor.log().contains(core::log_level::WARN, "Couldn't save Show on Play. "));
        CHECK(editor.log().contains(core::log_level::WARN, "This choice lasts for this session."));
    }


    TEST_CASE("game_panel - constructs titled Game, open, with nothing shown yet") {
        game_panel panel = {};
        CHECK(panel.title() == "Game");
        CHECK(panel.is_open());
        CHECK(panel.status() == game_view_status::NO_SCENE);
        CHECK(panel.pictures_drawn() == 0);
        CHECK(panel.views_submitted() == 0);
        CHECK_FALSE(panel.routes_mouse_to_game());
        CHECK_FALSE(panel.routes_keyboard_to_game());
        // The window's identity is the registry name once the workspace gave it one, so a saved layout keeps it.
        CHECK(panel.window_name() == "Game");
        panel.set_registry_name("game");
        CHECK(panel.window_name() == "Game###game");
    }

    TEST_CASE("game_view_status - every status has a wire name") {
        CHECK(to_string(game_view_status::NO_SCENE) == "no_scene");
        CHECK(to_string(game_view_status::NO_CAMERA) == "no_camera");
        CHECK(to_string(game_view_status::CAMERA) == "camera");
    }

    TEST_CASE("game_panel - says why nothing is shown without a scene or without an enabled camera") {
        SUBCASE("no scene") {
            editor_test::headless_editor_options options = {};
            options.withScene = false;
            editor_test::headless_editor editor(options);
            game_panel panel = {};
            imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
            editor_test::ui_kit uiKit;
            draw_pinned(editor.context(), panel, scope);
            CHECK(panel.status() == game_view_status::NO_SCENE);
            CHECK(panel.pictures_drawn() == 0);
        }
        SUBCASE("no camera, then one, then disabled") {
            editor_test::headless_editor editor = {};
            game_panel panel = {};
            imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
            editor_test::ui_kit uiKit;
            (void) editor.create_entity("NotACamera");
            draw_pinned(editor.context(), panel, scope);
            CHECK(panel.status() == game_view_status::NO_CAMERA);
            const std::string camera = editor.create_entity("Camera");
            (void) editor.ok("component.add", core::json::object({{"entity", camera}, {"type", "camera"}}));
            editor.pump(2);
            draw_pinned(editor.context(), panel, scope);
            CHECK(panel.status() == game_view_status::CAMERA);
            // Headless there is no renderer: the camera resolves and nothing is drawn or shown.
            CHECK(panel.views_submitted() == 0);
            CHECK(panel.pictures_drawn() == 0);
            (void) editor.ok("entity.set_enabled", core::json::object({{"entity", camera}, {"enabled", false}}));
            editor.pump(2);
            draw_pinned(editor.context(), panel, scope);
            CHECK(panel.status() == game_view_status::NO_CAMERA);
        }
    }

    TEST_CASE("game_panel - the play-mode border frames the picture while playing or paused, never while editing") {
        editor_test::headless_editor editor = {};
        game_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        const editor::theme_colour &play = editor.context().themes().active().colours.play;
        const auto border_vertices = [&]() {
            draw_pinned(editor.context(), panel, scope);
            return editor_test::count_vertices(ImGui::FindWindowByName(std::string(panel.window_name()).c_str()), play);
        };
        CHECK(border_vertices() == 0);
        (void) editor.ok("play.start");
        CHECK(border_vertices() > 0);
        (void) editor.ok("play.pause");
        CHECK(border_vertices() > 0);
        (void) editor.ok("play.stop");
        CHECK(border_vertices() == 0);
    }

    TEST_CASE("game_panel - losing input during Scene navigation leaves the Scene pointer locked") {
        editor_test::headless_editor editor = {};
        game_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        auto &context = editor.context();
        auto &window = CONJURE_REQUIRE_NOT_NULL(context.engine_context().window);
        (void) editor.ok("play.start");
        const auto draw = [&] { draw_pinned(context, panel, scope, math::vec2(400.0f, 600.0f), true); };
        draw();
        scope.set_mouse(panel.rect_min() + panel.rect_size() * 0.5f, false);
        draw();
        draw();
        REQUIRE(panel.routes_mouse_to_game());
        context.set_scene_flying(true);
        CONJURE_REQUIRE_OK(window.set_cursor_mode(platform::cursor_mode::DISABLED));
        draw();
        CHECK_FALSE(panel.routes_mouse_to_game());
        CHECK_FALSE(panel.routes_keyboard_to_game());
        panel.update(context);
        CHECK(window.current_cursor_mode() == platform::cursor_mode::DISABLED);
        context.set_scene_flying(false);
        CONJURE_REQUIRE_OK(window.set_cursor_mode(platform::cursor_mode::NORMAL));
    }

    TEST_CASE("game_panel - while playing the game gets the mouse over the picture and the keyboard with focus") {
        editor_test::headless_editor editor = {};
        game_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        const math::vec2 panelSize(400.0f, 600.0f);
        const ImGuiIO &io = ImGui::GetIO();
        draw_pinned(editor.context(), panel, scope, panelSize, true);
        const math::vec2 centre = panel.rect_min() + panel.rect_size() * 0.5f;

        // Editing: the panel is an ordinary window, ImGui keeps what it hovers and what has focus. The pointer rests
        // on the picture a frame before the click: the picture is an input surface other items may overlap, which
        // ImGui hovers from the frame after the pointer arrives.
        scope.set_mouse(centre, false);
        draw_pinned(editor.context(), panel, scope, panelSize, true);
        scope.set_mouse(centre, true);
        draw_pinned(editor.context(), panel, scope, panelSize, true);
        scope.set_mouse(centre, false);
        draw_pinned(editor.context(), panel, scope, panelSize, true);
        draw_pinned(editor.context(), panel, scope, panelSize, true);
        CHECK_FALSE(panel.routes_mouse_to_game());
        CHECK_FALSE(panel.routes_keyboard_to_game());
        CHECK(io.WantCaptureMouse);

        // Playing: the cursor over the picture and the focus (the click above) go to the game, one frame later.
        (void) editor.ok("play.start");
        draw_pinned(editor.context(), panel, scope, panelSize, true);
        CHECK(panel.routes_mouse_to_game());
        CHECK(panel.routes_keyboard_to_game());
        draw_pinned(editor.context(), panel, scope, panelSize, true);
        CHECK_FALSE(io.WantCaptureMouse);
        CHECK_FALSE(io.WantCaptureKeyboard);

        // A press that began on the picture keeps the mouse with the game off the panel.
        scope.set_mouse(centre, true);
        draw_pinned(editor.context(), panel, scope, panelSize, true);
        scope.set_mouse(math::vec2(600.0f, 300.0f), true);
        draw_pinned(editor.context(), panel, scope, panelSize, true);
        CHECK(panel.routes_mouse_to_game());
        scope.set_mouse(math::vec2(600.0f, 300.0f), false);
        draw_pinned(editor.context(), panel, scope, panelSize, true);
        draw_pinned(editor.context(), panel, scope, panelSize, true);
        // Released over another panel: that panel has the mouse again.
        CHECK_FALSE(panel.routes_mouse_to_game());
        CHECK(io.WantCaptureMouse);

        // Paused, the game reads no input: ImGui keeps it.
        scope.set_mouse(centre, false);
        (void) editor.ok("play.pause");
        draw_pinned(editor.context(), panel, scope, panelSize, true);
        draw_pinned(editor.context(), panel, scope, panelSize, true);
        CHECK_FALSE(panel.routes_mouse_to_game());
        CHECK_FALSE(panel.routes_keyboard_to_game());
        CHECK(io.WantCaptureMouse);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("game_panel - Game preview popups keep typing and the pointer out of gameplay") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("play.start");
        engine::application &app = editor.context().engine();
        auto probe = std::make_unique<game_panel_input_layer>(editor.context());
        game_panel &panel = probe->mPanel;
        app.layers().push_layer(std::move(probe));
        app.layers().push_layer(std::make_unique<engine::imgui_layer>());
        editor.pump();
        editor_test::ui_kit uiKit;
        testing::temp_directory fonts = {};
        uiKit.load_fonts(fonts.path());
        auto &window = CONJURE_REQUIRE_NOT_NULL(app.context().window);
        auto &events = CONJURE_REQUIRE_NOT_NULL(window.as_null());
        const auto &input = CONJURE_REQUIRE_NOT_NULL(app.context().input);
        const auto click = [&](math::vec2 at) {
            events.push_event(platform::mouse_move_event{.position = at});
            editor.pump(2);
            for (const auto action : {platform::button_action::PRESS, platform::button_action::RELEASE}) {
                events.push_event(platform::mouse_button_event{
                  .button = platform::mouse_button::LEFT, .action = action
                });
                editor.pump();
            }
            editor.pump(4);
        };
        const auto press = [&](bool reachesGame) {
            CHECK(panel.routes_keyboard_to_game() == reachesGame);
            CHECK(ImGui::GetIO().WantCaptureKeyboard == !reachesGame);
            events.push_event(platform::key_event{
              .keyCode = platform::key::W, .action = platform::button_action::PRESS
            });
            editor.pump();
            CHECK(input.snapshot().is_key_down(platform::key::W) == reachesGame);
            events.push_event(platform::key_event{
              .keyCode = platform::key::W, .action = platform::button_action::RELEASE
            });
            editor.pump(2);
            REQUIRE_FALSE(input.snapshot().is_key_down(platform::key::W));
        };
        editor.pump(3);
        click(panel.rect_min() + panel.rect_size() * 0.5f);
        press(true);
        CONJURE_REQUIRE_OK(app.set_game_cursor_mode(platform::cursor_mode::HIDDEN));
        CONJURE_REQUIRE_OK(app.release_game_cursor());
        panel.request_previews();
        editor.pump(4);
        press(false);
        CHECK(app.game_cursor_released());
        const auto &record = uiKit.kit().record();
        click(CONJURE_REQUIRE_NOT_NULL(record.find("customise")).bounds.centre());
        click(CONJURE_REQUIRE_NOT_NULL(record.find("add_preview")).bounds.centre());
        click(CONJURE_REQUIRE_NOT_NULL(record.find("##preview_name")).bounds.centre());
        press(false);
        CHECK(app.game_cursor_released());
        click(CONJURE_REQUIRE_NOT_NULL(record.find("cancel")).bounds.centre());
        press(true);
        CHECK_FALSE(app.game_cursor_released());
        (void) editor.ok("play.stop");
    }

    TEST_CASE("game_panel - the Customise window's Add button shows its whole word") {
        // A fixed width left "A..." of it with the editor's own fonts.
        const std::array<std::filesystem::path, 1> folders = {editor_test::bundled_font_folder()};
        editor_test::headless_editor editor = {};
        game_panel panel = {};
        imgui_frame_scope scope(math::vec2(1280.0f, 800.0f));
        editor_test::ui_kit uiKit;
        REQUIRE(uiKit.kit().applied_theme().has_value());
        CONJURE_REQUIRE_OK(uiKit.kit().type().try_rebuild(*uiKit.kit().applied_theme(), 1.0f, folders));
        uiKit.kit().set_metrics(nullptr);
        draw_pinned(editor.context(), panel, scope);
        panel.request_previews();
        draw_pinned(editor.context(), panel, scope);
        draw_pinned(editor.context(), panel, scope);
        const auto &record = uiKit.kit().record();
        ImGui::ActivateItemByID(CONJURE_REQUIRE_NOT_NULL(record.find("customise")).id);
        for (int frame = 0; frame < 4; ++frame) {
            draw_pinned(editor.context(), panel, scope);
        }
        const kit::record_item &add = CONJURE_REQUIRE_NOT_NULL(record.find("add_preview"));
        const kit::button_props whole = {
          .label = "Add", .icon = "action.add", .height = kit::control_height::TINY,
        };
        CHECK(add.bounds.width() >= kit::measure(whole, uiKit.kit().metrics(), uiKit.kit().tokens()).x);

        // Its title is a prompt's, in the body, and its content ends where its buttons do.
        const kit::record_item &title = CONJURE_REQUIRE_NOT_NULL(record.find("customise_previews"));
        const ImGuiWindow &window = CONJURE_REQUIRE_NOT_NULL(ImGui::GetTopMostPopupModal());
        CHECK((window.Flags & ImGuiWindowFlags_NoTitleBar) != 0);
        CHECK(title.bounds.min.y > window.Pos.y);
        CHECK(add.bounds.max.x == CONJURE_REQUIRE_NOT_NULL(record.find("cancel")).bounds.max.x);
    }

    TEST_CASE("regression - #306 the first press over the Game picture reaches the HUD once at the pointer") {
        // A real screen with one button in its top left quarter. The rest belongs to gameplay.
        editor_test::headless_editor_options options = {};
        options.extraProjectJson = editor_test::HUD_PROJECT_JSON;
        options.beforeStart = [](const std::filesystem::path &project) {
            const std::filesystem::path folder = project / "assets" / "ui";
            std::filesystem::create_directories(folder);
            std::ofstream registry(folder / "game.uiregistry.json");
            registry << editor_test::HUD_REGISTRY;
            std::ofstream hud(folder / "hud.ui.json");
            hud << R"({"format":"conjure.ui","version":1,"kind":"SCREEN","nextNodeId":3,"nextMemberId":2,
              "contract":{"name":"Hud","properties":[],"events":[{"id":1,"name":"Clicked","payload":[]}]},
              "root":{"id":1,"type":"panel","name":"Root","children":[
                {"id":2,"type":"button","name":"Go","layout":{"pivot":[0,0],
                  "x":{"anchor":0,"position":0,"size":{"mode":"FIXED","value":960}},
                  "y":{"anchor":0,"position":0,"size":{"mode":"FIXED","value":540}}}}]},
              "bindings":[],"routes":[{"node":2,"on":"clicked","do":[{"do":"emit","event":"Clicked"}]}]})";
            REQUIRE(registry.good());
            REQUIRE(hud.good());
        };
        editor_test::headless_editor editor(options);
        (void) editor.ok("play.start");
        editor_test::show_hud(editor);
        engine::application &app = editor.context().engine();
        auto probe = std::make_unique<game_panel_input_layer>(editor.context());
        game_panel_input_layer &game = *probe;
        app.layers().push_layer(std::move(probe));
        app.layers().push_layer(std::make_unique<engine::imgui_layer>());
        editor.pump();   // attach both layers
        editor_test::ui_kit uiKit;
        platform::window &window = CONJURE_REQUIRE_NOT_NULL(app.context().window);
        platform::null_backend &events = CONJURE_REQUIRE_NOT_NULL(window.as_null());
        const platform::input &input = CONJURE_REQUIRE_NOT_NULL(app.context().input);
        const auto &runtime = CONJURE_REQUIRE_NOT_NULL(app.context().ui);
        const math::vec2 other(650.0f, 200.0f);
        const auto move = [&](math::vec2 point) {
            events.push_event(platform::mouse_move_event{.position = point});
        };
        const auto button = [&](platform::button_action action) {
            events.push_event(platform::mouse_button_event{.button = platform::mouse_button::LEFT, .action = action});
        };
        move(other);
        editor.pump(3);
        REQUIRE(ImGui::GetIO().WantCaptureMouse);
        REQUIRE_FALSE(game.mPanel.routes_mouse_to_game());
        const math::vec2 target = game.mPanel.rect_min() + game.mPanel.rect_size() * 0.2f;
        const u64 before = runtime.counters().occurrencesQueued;
        game.mMoves = 0;
        // Reach every sibling SUBCASE so doctest can schedule it, even when this path has its own checks.
        bool checkSingleClick = true;
        SUBCASE("a jump, press and release in one pump") {
            move(target);
            button(platform::button_action::PRESS);
            button(platform::button_action::RELEASE);
        }
        SUBCASE("one move then a press in the next pump without another move") {
            move(target);
            editor.pump();
            CHECK(app.ui_capture() == engine::ui_capture_flags::POINTER);
            button(platform::button_action::PRESS);
            editor.pump();
            CHECK_FALSE(input.snapshot().is_mouse_button_down(platform::mouse_button::LEFT));
            button(platform::button_action::RELEASE);
        }
        SUBCASE("a press after the ordinary hover handoff") {
            move(target);
            editor.pump(4);
            REQUIRE_FALSE(ImGui::GetIO().WantCaptureMouse);
            button(platform::button_action::PRESS);
            button(platform::button_action::RELEASE);
        }
        SUBCASE("a fresh stationary press on focus gain uses the last delivered move") {
            move(target);
            editor.pump(4);
            REQUIRE(app.ui_capture() == engine::ui_capture_flags::POINTER);
            events.simulate_focus(false);
            SUBCASE("both transitions in one pump") {
                REQUIRE_FALSE(window.is_focused());
            }
            SUBCASE("a frame without focus") {
                editor.pump();
                REQUIRE(input.snapshot().mousePosition == target);
            }
            events.simulate_focus(true);
            button(platform::button_action::PRESS);
            button(platform::button_action::RELEASE);
        }
        SUBCASE("focus gain cannot revive a position lost while unfocused") {
            move(target);
            editor.pump(4);
            events.simulate_focus(false);
            SUBCASE("the window lost the pointer") {
                events.push_event(platform::cursor_enter_event{.entered = false});
            }
            SUBCASE("the editor kept a move in the picture") {
                move(target + math::vec2(5.0f));
            }
            events.simulate_focus(true);
            button(platform::button_action::PRESS);
            button(platform::button_action::RELEASE);
            editor.pump();
            CHECK(game.mMoves == 1);
            CHECK(game.mPresses == 0);
            CHECK(game.mReleases == 1);
            CHECK(input.snapshot().mousePosition == target);
            CHECK(app.ui_capture() == engine::ui_capture_flags::NONE);
            CHECK(runtime.counters().occurrencesQueued == before);
            checkSingleClick = false;
        }
        SUBCASE("leaving for the editor clears GAME hover and a real move back restores it") {
            app.context().input->inject(
              platform::key_event{.keyCode = platform::key::W, .action = platform::button_action::PRESS}
            );
            move(target);
            editor.pump(4);
            REQUIRE_FALSE(ImGui::GetIO().WantCaptureMouse);
            REQUIRE(app.ui_capture() == engine::ui_capture_flags::POINTER);
            REQUIRE(input.snapshot().is_key_down(platform::key::W));
            game.mMoves = 0;
            move(other);
            editor.pump();
            CHECK(app.ui_capture() == engine::ui_capture_flags::NONE);
            editor.pump(3);
            CHECK(app.ui_capture() == engine::ui_capture_flags::NONE);
            CHECK(input.snapshot().is_key_down(platform::key::W));
            CHECK(input.snapshot().mousePosition == target);
            CHECK(game.mMoves == 0);
            CHECK(game.mPresses == 0);
            CHECK(runtime.counters().occurrencesQueued == before);
            move(target);
            editor.pump();
            REQUIRE(app.ui_capture() == engine::ui_capture_flags::POINTER);
            button(platform::button_action::PRESS);
            button(platform::button_action::RELEASE);
        }
        SUBCASE("a stationary press after uncovering the same point still belongs to the HUD") {
            move(target);
            editor.pump(4);
            game.mCovered = true;
            editor.pump();
            move(target);
            editor.pump();
            CHECK(app.ui_capture() == engine::ui_capture_flags::NONE);
            CHECK(game.mMoves == 1);
            game.mCovered = false;
            editor.pump(4);
            button(platform::button_action::PRESS);
            button(platform::button_action::RELEASE);
        }
        SUBCASE("a gameplay drag out of the picture keeps the held button and gets the final move") {
            move(game.mPanel.rect_min() + game.mPanel.rect_size() * 0.8f);
            button(platform::button_action::PRESS);
            editor.pump();
            REQUIRE(input.snapshot().is_mouse_button_down(platform::mouse_button::LEFT));
            move(other);
            editor.pump();
            CHECK(game.mMoves == 2);
            CHECK(game.mPointer == other);
            CHECK(input.snapshot().mousePosition == other);
            CHECK(input.snapshot().is_mouse_button_down(platform::mouse_button::LEFT));
            button(platform::button_action::RELEASE);
            editor.pump();
            CHECK(game.mPresses == 1);
            CHECK(game.mReleases == 1);
            CHECK(input.snapshot().is_mouse_button_released(platform::mouse_button::LEFT));
            CHECK(runtime.counters().occurrencesQueued == before);
            checkSingleClick = false;
        }
        SUBCASE("a fresh stationary press after resuming at the same pointer") {
            move(target);
            editor.pump(4);
            (void) editor.ok("play.pause");
            editor.pump();
            (void) editor.ok("play.resume");
            editor.pump(4);
            REQUIRE(input.snapshot().mousePosition == target);
            button(platform::button_action::PRESS);
            button(platform::button_action::RELEASE);
        }
        SUBCASE("a settled hover cannot leave the next editor press with the game") {
            move(target);
            editor.pump(4);
            REQUIRE_FALSE(ImGui::GetIO().WantCaptureMouse);
            REQUIRE(app.ui_capture() == engine::ui_capture_flags::POINTER);
            game.mMoves = 0;
            bool dragIn = false;
            SUBCASE("paused with the pointer still") {
                (void) editor.ok("play.pause");
            }
            SUBCASE("stopped before the press") {
                (void) editor.ok("play.stop");
            }
            SUBCASE("another panel covers the stopped pointer") {
                game.mCovered = true;
                editor.pump();
            }
            SUBCASE("the pointer moves on the covering panel") {
                game.mCovered = true;
                editor.pump();
                move(target + math::vec2(2.0f));
            }
            SUBCASE("a popup takes the next press") {
                game.mPopup = true;
                editor.pump();
                REQUIRE_FALSE(ImGui::GetCurrentContext()->OpenPopupStack.empty());
            }
            SUBCASE("the Game panel closed") {
                game.mPanel.set_open(false);
                editor.pump();
            }
            SUBCASE("the window lost focus") {
                events.simulate_focus(false);
                move(target);
            }
            SUBCASE("a drag starts over the editor and crosses the game") {
                move(other);
                dragIn = true;
            }
            REQUIRE_FALSE(ImGui::GetIO().WantCaptureMouse);
            button(platform::button_action::PRESS);
            if (dragIn) {
                move(target);
            }
            button(platform::button_action::RELEASE);
            editor.pump();
            CHECK(game.mMoves == 0);
            CHECK(game.mPresses == 0);
            CHECK(game.mReleases == 1);
            CHECK_FALSE(input.snapshot().is_mouse_button_down(platform::mouse_button::LEFT));
            CHECK(runtime.counters().occurrencesQueued == before);
            checkSingleClick = false;
        }
        SUBCASE("losing the game during a press cancels the armed button and lets the release through") {
            move(target);
            button(platform::button_action::PRESS);
            editor.pump();
            REQUIRE(game.mPresses == 1);
            REQUIRE(app.ui_capture() == engine::ui_capture_flags::POINTER);
            SUBCASE("a stationary release while paused") {
                (void) editor.ok("play.pause");
            }
            SUBCASE("a drag out and release while paused") {
                (void) editor.ok("play.pause");
                move(other);
            }
            SUBCASE("paused and resumed before the release") {
                (void) editor.ok("play.pause");
                editor.pump();
                (void) editor.ok("play.resume");
                editor.pump();
            }
            SUBCASE("the panel closes before the release") {
                game.mPanel.set_open(false);
                editor.pump();
            }
            SUBCASE("focus loss and return before the release") {
                events.simulate_focus(false);
                events.simulate_focus(true);
            }
            button(platform::button_action::RELEASE);
            editor.pump();
            CHECK(game.mPresses == 1);
            CHECK(game.mReleases == 1);
            CHECK_FALSE(input.snapshot().is_mouse_button_down(platform::mouse_button::LEFT));
            CHECK(runtime.counters().occurrencesQueued == before);
            editor.pump(3);
            CHECK(runtime.counters().occurrencesQueued == before);
            checkSingleClick = false;
        }
        SUBCASE("pause still releases a button held in gameplay") {
            move(game.mPanel.rect_min() + game.mPanel.rect_size() * 0.8f);
            button(platform::button_action::PRESS);
            editor.pump();
            REQUIRE(input.snapshot().is_mouse_button_down(platform::mouse_button::LEFT));
            (void) editor.ok("play.pause");
            button(platform::button_action::RELEASE);
            editor.pump();
            CHECK(input.snapshot().is_mouse_button_released(platform::mouse_button::LEFT));
            CHECK_FALSE(input.snapshot().is_mouse_button_down(platform::mouse_button::LEFT));
            CHECK(game.mReleases == 1);
            checkSingleClick = false;
        }
        SUBCASE("only the press after focus returns in the same pump is admitted") {
            events.simulate_focus(false);
            move(target);
            button(platform::button_action::PRESS);
            button(platform::button_action::RELEASE);
            events.simulate_focus(true);
            move(target);
            button(platform::button_action::PRESS);
            button(platform::button_action::RELEASE);
            editor.pump();
            CHECK(game.mMoves == 1);
            CHECK(game.mPresses == 1);
            CHECK(game.mPressedAt == target);
            CHECK(game.mReleases == 2);
            CHECK(runtime.counters().occurrencesQueued == before + 1);
            checkSingleClick = false;
        }
        SUBCASE("a press outside the button goes to gameplay") {
            const math::vec2 blank = game.mPanel.rect_min() + game.mPanel.rect_size() * 0.8f;
            move(blank);
            button(platform::button_action::PRESS);
            editor.pump();
            CHECK(input.snapshot().mousePosition == blank);
            CHECK(input.snapshot().is_mouse_button_pressed(platform::mouse_button::LEFT));
            button(platform::button_action::RELEASE);
            editor.pump(4);
            CHECK(game.mPresses == 1);
            CHECK(game.mReleases == 1);
            CHECK(runtime.counters().occurrencesQueued == before);
            checkSingleClick = false;
        }
        SUBCASE("a drag out in the first pump does not click the button") {
            move(target);
            button(platform::button_action::PRESS);
            move(other);
            button(platform::button_action::RELEASE);
            editor.pump(4);
            CHECK(game.mPresses == 1);
            CHECK(game.mPressedAt == target);
            CHECK(game.mPointer == other);
            CHECK(runtime.counters().occurrencesQueued == before);
            checkSingleClick = false;
        }
        SUBCASE("the editor keeps a press over a covered or paused picture") {
            SUBCASE("another panel is in front") {
                game.mCovered = true;
            }
            SUBCASE("the game is paused") {
                (void) editor.ok("play.pause");
            }
            editor.pump();
            move(target);
            button(platform::button_action::PRESS);
            button(platform::button_action::RELEASE);
            editor.pump(4);
            CHECK(game.mPresses == 0);
            CHECK(runtime.counters().occurrencesQueued == before);
            checkSingleClick = false;
        }
        SUBCASE("a drag starting in the editor still belongs to the editor") {
            button(platform::button_action::PRESS);
            move(target);
            button(platform::button_action::RELEASE);
            editor.pump();
            CHECK(game.mMoves == 0);
            CHECK(game.mPresses == 0);
            CHECK(runtime.counters().occurrencesQueued == before);
            checkSingleClick = false;
        }
        SUBCASE("pause between the last picture and the next event pump") {
            (void) editor.ok("play.pause");
            move(target);
            button(platform::button_action::PRESS);
            button(platform::button_action::RELEASE);
            editor.pump();
            CHECK(game.mMoves == 0);
            CHECK(game.mPresses == 0);
            CHECK(runtime.counters().occurrencesQueued == before);
            checkSingleClick = false;
        }
        SUBCASE("a closed panel no longer hands its old rectangle to the game") {
            game.mPanel.set_open(false);
            editor.pump();
            move(target);
            button(platform::button_action::PRESS);
            button(platform::button_action::RELEASE);
            editor.pump();
            CHECK(game.mMoves == 0);
            CHECK(game.mPresses == 0);
            checkSingleClick = false;
        }
        SUBCASE("a mouse released to the editor cancels a HUD press and takes its hover") {
            move(target);
            editor.pump(4);
            REQUIRE(runtime.captures_pointer());
            bool pause = false;
            bool away = false;
            auto mode = platform::cursor_mode::HIDDEN;
            SUBCASE("Shift+F1 while confined") {
                mode = platform::cursor_mode::CAPTURED;
                SUBCASE("let go over another panel") {
                    away = true;
                }
                SUBCASE("return before release") {
                    away = false;
                }
            }
            SUBCASE("Shift+F1 while hidden") {
                SUBCASE("let go over another panel") {
                    away = true;
                }
                SUBCASE("return before release") {
                    away = false;
                }
            }
            SUBCASE("F5 while hidden") {
                pause = true;
                SUBCASE("let go over another panel") {
                    away = true;
                }
                SUBCASE("return before release") {
                    away = false;
                }
            }
            CONJURE_REQUIRE_OK(app.set_game_cursor_mode(mode));
            button(platform::button_action::PRESS);
            editor.pump();
            REQUIRE(game.mPresses == 1);
            REQUIRE_FALSE(input.snapshot().is_mouse_button_down(platform::mouse_button::LEFT));
            if (pause) {
                (void) editor.ok("play.pause");
            } else {
                editor::ui::support::release_game_cursor(editor.context());
            }
            REQUIRE(window.current_cursor_mode() == platform::cursor_mode::NORMAL);
            CHECK_FALSE(runtime.captures_pointer());
            // Neither an early move through last frame's capture decision nor re-entry can restore hover.
            events.push_event(platform::cursor_enter_event{.entered = true});
            move(target);
            editor.pump();
            CHECK_FALSE(runtime.captures_pointer());
            if (away) {
                move(other);
                editor.pump(3);
                CHECK_FALSE(runtime.captures_pointer());
            } else {
                if (pause) {
                    (void) editor.ok("play.resume");
                    editor.pump();   // Game checks its current focus when it draws.
                } else {
                    CONJURE_REQUIRE_OK(app.return_game_cursor());
                }
                CHECK(window.current_cursor_mode() == mode);
                REQUIRE(runtime.captures_pointer());
            }
            button(platform::button_action::RELEASE);
            editor.pump(3);
            CHECK(game.mReleases == 1);
            CHECK(runtime.counters().occurrencesQueued == before);
            checkSingleClick = false;
        }
        SUBCASE("a popup blocks the resting pointer on the first resumed frame") {
            (void) editor.ok("play.pause");
            editor.pump(2);
            move(target);
            editor.pump(3);
            game.mPopup = true;
            (void) editor.ok("play.resume");
            editor.pump();
            REQUIRE_FALSE(ImGui::GetCurrentContext()->OpenPopupStack.empty());
            REQUIRE(input.snapshot().mousePosition != target);
            bool cancelled = false;
            SUBCASE("the popup closes") {
                cancelled = false;
            }
            SUBCASE("the pointer leaves before it closes") {
                events.push_event(platform::cursor_enter_event{.entered = false});
                cancelled = true;
            }
            SUBCASE("focus leaves before it closes") {
                events.simulate_focus(false);
                events.simulate_focus(true);
                cancelled = true;
            }
            ImGui::ClosePopupToLevel(0, false);
            editor.pump(3);
            CHECK((input.snapshot().mousePosition == target) == !cancelled);
            button(platform::button_action::PRESS);
            button(platform::button_action::RELEASE);
            editor.pump(3);
            CHECK(game.mMoves == 0);
            CHECK(game.mPresses == (cancelled ? 0u : 1u));
            CHECK(game.mReleases == 1);
            CHECK(runtime.counters().occurrencesQueued == before + (cancelled ? 0u : 1u));
            checkSingleClick = false;
        }
        SUBCASE("a normal cursor moves while paused and clicks the HUD without another move") {
            (void) editor.ok("play.pause");
            editor.pump(2);
            move(target);
            editor.pump(3);
            REQUIRE(input.snapshot().mousePosition != target);
            (void) editor.ok("play.resume");
            editor.pump(2);
            CHECK(input.snapshot().mousePosition == target);
            CHECK(input.snapshot().mouseDelta == math::vec2(0.0f));
            button(platform::button_action::PRESS);
            button(platform::button_action::RELEASE);
            editor.pump(3);
            CHECK(game.mMoves == 0);
            CHECK(game.mPresses == 1);
            CHECK(game.mReleases == 1);
            CHECK(runtime.counters().occurrencesQueued == before + 1);
            checkSingleClick = false;
        }
        SUBCASE("the handoff does not bypass capture for games that hold the mouse") {
            platform::cursor_mode mode = platform::cursor_mode::NORMAL;
            SUBCASE("mouse look") {
                mode = platform::cursor_mode::DISABLED;
            }
            SUBCASE("a confined mouse") {
                mode = platform::cursor_mode::CAPTURED;
            }
            CONJURE_REQUIRE_OK(window.set_cursor_mode(mode));
            move(target);
            button(platform::button_action::PRESS);
            button(platform::button_action::RELEASE);
            editor.pump();
            CHECK(game.mMoves == 0);
            CHECK(game.mPresses == 0);
            CHECK(runtime.counters().occurrencesQueued == before);
            CONJURE_REQUIRE_OK(window.set_cursor_mode(platform::cursor_mode::NORMAL));
            return;
        }
        if (!checkSingleClick) {
            return;
        }
        // Let ImGui apply the held press and release as well. It may focus the panel but never clicks twice.
        editor.pump();
        CHECK(app.ui_capture() == engine::ui_capture_flags::POINTER);
        CHECK(input.snapshot().mousePosition == target);
        CHECK_FALSE(input.snapshot().is_mouse_button_pressed(platform::mouse_button::LEFT));
        CHECK(runtime.counters().occurrencesQueued == before + 1);
        editor.pump(4);
        CHECK(game.mMoves == 1);
        CHECK(game.mPresses == 1);
        CHECK(game.mPressedAt == target);
        CHECK(game.mReleases == 1);
        CHECK(runtime.counters().occurrencesQueued == before + 1);
    }

    TEST_CASE("regression - game_panel the editor gets its cursor back when the game stops getting the input") {
        // A game shares the editor's window: its "click to capture the mouse" (input_set_cursor_mode) used to leave
        // the editor's cursor disabled after Stop. On the null window the mode is kept in memory.
        editor_test::headless_editor editor = {};
        platform::window *window = editor.context().engine_context().window;
        REQUIRE(window != nullptr);
        REQUIRE(window->current_cursor_mode() == platform::cursor_mode::NORMAL);
        game_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        const math::vec2 panelSize(400.0f, 600.0f);
        const auto frame = [&]() {
            draw_pinned(editor.context(), panel, scope, panelSize, true);
        };
        frame();
        const math::vec2 centre = panel.rect_min() + panel.rect_size() * 0.5f;

        // The panel focused by a click, then play: the game gets the mouse and the keyboard and captures the cursor
        // as the binding does. While the game has the input its mode stands.
        scope.set_mouse(centre, false);
        frame();
        scope.set_mouse(centre, true);
        frame();
        scope.set_mouse(centre, false);
        frame();
        (void) editor.ok("play.start");
        frame();
        REQUIRE(panel.routes_mouse_to_game());
        REQUIRE(panel.routes_keyboard_to_game());
        CONJURE_REQUIRE_OK(window->set_cursor_mode(platform::cursor_mode::DISABLED));
        frame();
        frame();
        CHECK(window->current_cursor_mode() == platform::cursor_mode::DISABLED);

        SUBCASE("play stops") {
            (void) editor.ok("play.stop");
            frame();
            CHECK(window->current_cursor_mode() == platform::cursor_mode::NORMAL);
        }
        SUBCASE("play pauses, and the game captures again after resuming") {
            (void) editor.ok("play.pause");
            frame();
            CHECK(window->current_cursor_mode() == platform::cursor_mode::NORMAL);
            (void) editor.ok("play.resume");
            frame();
            frame();
            CONJURE_REQUIRE_OK(window->set_cursor_mode(platform::cursor_mode::DISABLED));
            frame();
            CHECK(window->current_cursor_mode() == platform::cursor_mode::DISABLED);
            (void) editor.ok("play.stop");
            frame();
            CHECK(window->current_cursor_mode() == platform::cursor_mode::NORMAL);
        }
        SUBCASE("another panel takes the focus") {
            scope.set_mouse(math::vec2(600.0f, 300.0f), true);
            frame();
            scope.set_mouse(math::vec2(600.0f, 300.0f), false);
            frame();
            frame();
            CHECK_FALSE(panel.routes_keyboard_to_game());
            CHECK(window->current_cursor_mode() == platform::cursor_mode::NORMAL);
            // Still playing: a game that sets its mode again without the input keeps it (no fight every frame).
            CONJURE_REQUIRE_OK(window->set_cursor_mode(platform::cursor_mode::HIDDEN));
            frame();
            CHECK(window->current_cursor_mode() == platform::cursor_mode::HIDDEN);
            (void) editor.ok("play.stop");
            frame();
            CHECK(window->current_cursor_mode() == platform::cursor_mode::NORMAL);
        }
        SUBCASE("the panel is hidden") {
            for (int index = 0; index < 2; ++index) {
                panel.update(editor.context());
                scope.begin_frame();
                scope.end_frame();
            }
            CHECK(window->current_cursor_mode() == platform::cursor_mode::NORMAL);
            (void) editor.ok("play.stop");
        }
    }

    TEST_CASE("regression - issue 329 game_panel a game that holds the cursor keeps the mouse off the picture") {
        // Mouse look stopped turning where the hidden cursor's position left the panel.
        editor_test::headless_editor editor = {};
        platform::window *window = editor.context().engine_context().window;
        REQUIRE(window != nullptr);
        game_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        const math::vec2 other(600.0f, 300.0f);
        const auto frames = [&](const math::vec2 &position, bool down) {
            scope.set_mouse(position, down);
            draw_pinned(editor.context(), panel, scope, math::vec2(400.0f, 600.0f), true);
            draw_pinned(editor.context(), panel, scope, math::vec2(400.0f, 600.0f), true);
            return panel.routes_mouse_to_game();
        };
        (void) frames(math::vec2(200.0f, 300.0f), false);
        const math::vec2 centre = panel.rect_min() + panel.rect_size() * 0.5f;
        (void) editor.ok("play.start");
        CHECK(frames(centre, true));
        CHECK(frames(centre, false));
        REQUIRE(panel.routes_keyboard_to_game());

        SUBCASE("a cursor the game does not hold is the other panel's there") {
            for (const platform::cursor_mode mode : {platform::cursor_mode::NORMAL, platform::cursor_mode::HIDDEN}) {
                CONJURE_REQUIRE_OK(window->set_cursor_mode(mode));
                CHECK_FALSE(frames(other, false));
                CHECK(ImGui::GetIO().WantCaptureMouse);
                CHECK(frames(centre, false));
            }
        }
        SUBCASE("held, it is the game's wherever it is, until another panel takes the focus") {
            using platform::cursor_mode;
            for (const cursor_mode mode : {cursor_mode::DISABLED, cursor_mode::CAPTURED}) {
                CAPTURE(static_cast<u32>(mode));
                CONJURE_REQUIRE_OK(window->set_cursor_mode(mode));
                CHECK(frames(other, false));
                CHECK(frames(math::vec2(-900.0f, 5000.0f), false));
                CHECK_FALSE(ImGui::GetIO().WantCaptureMouse);
                CHECK(window->current_cursor_mode() == mode);
                // Over the picture too: the focus is what counts now.
                CHECK(frames(centre, false));
                ImGui::SetWindowFocus("Other");
                (void) frames(centre, false);
                CHECK_FALSE(panel.routes_keyboard_to_game());
                CHECK(window->current_cursor_mode() == platform::cursor_mode::NORMAL);
                // The next click is the panel's it lands in.
                CHECK_FALSE(frames(other, false));
                CHECK_FALSE(frames(other, true));
                CHECK(ImGui::GetIO().WantCaptureMouse);
                CHECK_FALSE(frames(other, false));
                CHECK(frames(centre, false));
                CHECK(window->current_cursor_mode() == platform::cursor_mode::NORMAL);
                CHECK(frames(centre, true));
                CHECK(frames(centre, false));
                CHECK(panel.routes_keyboard_to_game());
                // That click brought the game's mode back.
                CHECK(window->current_cursor_mode() == mode);
            }
        }
        SUBCASE("a game that sets its mode in every update gets it taken once, not every frame") {
            u32 taken = 0;
            CONJURE_REQUIRE_OK(window->set_cursor_mode(platform::cursor_mode::DISABLED));
            draw_pinned(editor.context(), panel, scope, math::vec2(400.0f, 600.0f), true);
            ImGui::SetWindowFocus("Other");
            for (u32 round = 0; round < 8; ++round) {
                CONJURE_REQUIRE_OK(window->set_cursor_mode(platform::cursor_mode::DISABLED));
                draw_pinned(editor.context(), panel, scope, math::vec2(400.0f, 600.0f), true);
                taken += window->current_cursor_mode() == platform::cursor_mode::NORMAL ? 1u : 0u;
            }
            CHECK(taken == 1);
        }
        (void) editor.ok("play.stop");
    }

    TEST_CASE("game_panel - while playing the GAME surface is the picture, from window coordinates to its pixels") {
        editor_test::headless_editor editor = {};
        editor_context &context = editor.context();
        game_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        const math::vec2 origin(120.0f, 40.0f);
        const math::vec2 size(480.0f, 360.0f);
        const engine::game_ui_surface hidden = engine::game_ui_surface::hidden();

        // Editing, nothing is handed over: the surface is empty, never the window.
        draw_placed(context, panel, scope, origin, size);
        draw_placed(context, panel, scope, origin, size);
        CHECK(game_surface(context) == hidden);

        // Playing, at 100 % and at 150 % framebuffer pixels per window unit: the picture's corners map to the origin
        // and the far corner of its pixels (headless there is no renderer, so no target: the pixels the picture
        // would give one).
        (void) editor.ok("play.start");
        for (const f32 scale : {1.0f, 1.5f}) {
            CAPTURE(scale);
            ImGui::GetIO().DisplayFramebufferScale = ImVec2(scale, scale);
            draw_placed(context, panel, scope, origin, size);
            const engine::game_ui_surface surface = game_surface(context);
            REQUIRE(surface.mode == engine::game_ui_surface_mode::PICTURE);
            CHECK_FALSE(surface.is_empty());
            const math::vec2 min = panel.rect_min();
            const math::vec2 max = panel.rect_min() + panel.rect_size();
            // The picture sits at the window's offset in the display, below its tab.
            CHECK(min.x >= origin.x);
            CHECK(min.y > origin.y);
            CHECK(surface.windowRect == body_rect(panel));
            const math::vec2 pixels(
              static_cast<f32>(std::lround(panel.rect_size().x * scale)),
              static_cast<f32>(std::lround(panel.rect_size().y * scale))
            );
            CHECK(surface.surfaceSize == pixels);
            CHECK(same_point(surface.to_surface(min), math::vec2(0.0f)));
            CHECK(same_point(surface.to_surface(max), pixels));
            CHECK(same_point(surface.to_surface((min + max) * 0.5f), pixels * 0.5f));
        }
        ImGui::GetIO().DisplayFramebufferScale = ImVec2(1.0f, 1.0f);

        // Paused, the game is still there: the picture stays the surface, so its UI keeps drawing and protocol input
        // still reaches it (19 4.5), while a person's input stays with the editor.
        (void) editor.ok("play.pause");
        draw_placed(context, panel, scope, origin, size);
        const engine::game_ui_surface paused = game_surface(context);
        CHECK(paused.mode == engine::game_ui_surface_mode::PICTURE);
        CHECK(paused.windowRect == body_rect(panel));
        CHECK_FALSE(panel.routes_mouse_to_game());
        CHECK_FALSE(panel.routes_keyboard_to_game());
        (void) editor.ok("play.resume");
        draw_placed(context, panel, scope, origin, size);
        CHECK(game_surface(context).mode == engine::game_ui_surface_mode::PICTURE);

        // Stopped, there is no game: the next update() empties the surface at once, even though the panel was drawn
        // since the last one and is not drawn again.
        (void) editor.ok("play.stop");
        panel.update(context);
        CHECK(game_surface(context) == hidden);
        // A drawn frame while editing keeps it empty.
        draw_placed(context, panel, scope, origin, size);
        CHECK(game_surface(context) == hidden);
    }

    TEST_CASE("game_panel - while playing a hidden or closed panel, or one with no area, has an empty GAME surface") {
        editor_test::headless_editor editor = {};
        editor_context &context = editor.context();
        game_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        const math::vec2 origin(100.0f, 50.0f);
        const math::vec2 size(400.0f, 300.0f);
        const engine::game_ui_surface hidden = engine::game_ui_surface::hidden();
        (void) editor.ok("play.start");
        draw_placed(context, panel, scope, origin, size);
        REQUIRE(game_surface(context).mode == engine::game_ui_surface_mode::PICTURE);

        SUBCASE("the tab is hidden: the update() after a frame without a draw empties it, a draw hands it back") {
            // A frame in which the panel is not drawn: its update() still saw the last frame's draw.
            panel.update(context);
            scope.begin_frame();
            scope.end_frame();
            CHECK(game_surface(context).mode == engine::game_ui_surface_mode::PICTURE);
            // The next frame's update() finds no draw since the last one.
            panel.update(context);
            CHECK(game_surface(context) == hidden);
            scope.begin_frame();
            scope.end_frame();
            panel.update(context);
            CHECK(game_surface(context) == hidden);
            draw_placed(context, panel, scope, origin, size);
            CHECK(game_surface(context).mode == engine::game_ui_surface_mode::PICTURE);
        }
        SUBCASE("the panel is closed") {
            panel.set_open(false);
            draw_placed(context, panel, scope, origin, size);
            draw_placed(context, panel, scope, origin, size);
            CHECK(game_surface(context) == hidden);
        }
        SUBCASE("the panel has no area below its tab") {
            // The window shrinks to its tab: with no rounding and no minimum size nothing is left below it. The frame
            // that draws it so hands over the empty surface itself (its update() saw the last frame's draw).
            ImGui::GetStyle().WindowMinSize = ImVec2(1.0f, 1.0f);
            ImGui::GetStyle().WindowRounding = 0.0f;
            draw_placed(context, panel, scope, origin, math::vec2(size.x, 1.0f));
            const ImGuiWindow *window = ImGui::FindWindowByName(std::string(panel.window_name()).c_str());
            REQUIRE(window != nullptr);
            REQUIRE(window->InnerRect.GetHeight() <= 0.0f);
            CHECK(game_surface(context) == hidden);
            draw_placed(context, panel, scope, origin, math::vec2(size.x, 1.0f));
            CHECK(game_surface(context) == hidden);
        }
        (void) editor.ok("play.stop");
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("regression - issue 329 game_panel while playing, scripts measure the screen and the mouse in the "
              "picture") {
        // They got the editor window's size and its corner, so picking under the cursor missed everywhere but in a
        // panel that filled the window.
        editor_test::headless_editor editor = {};
        editor_context &context = editor.context();
        game_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        const math::vec2 origin(120.0f, 40.0f);
        const math::vec2 size(480.0f, 360.0f);
        scripting::script_runtime *scripts = context.scripting();
        REQUIRE(scripts != nullptr);
        const conjure_frame_block &block = scripts->frame_block();
        REQUIRE(context.engine_context().window != nullptr);
        platform::null_backend *window = context.engine_context().window->as_null();
        REQUIRE(window != nullptr);

        for (const f32 scale : {1.0f, 1.5f, 2.0f}) {
            CAPTURE(scale);
            ImGui::GetIO().DisplayFramebufferScale = ImVec2(scale, scale);
            // Drawn while editing: the first frame of the game already has the picture.
            draw_placed(context, panel, scope, origin, size);
            draw_placed(context, panel, scope, origin, size);
            (void) editor.ok("play.start");
            const math::vec2 pixels(
              static_cast<f32>(std::lround(panel.rect_size().x * scale)),
              static_cast<f32>(std::lround(panel.rect_size().y * scale))
            );
            // The cursor a quarter into the picture is at a quarter of the screen scripts see.
            const math::vec2 cursor = panel.rect_min() + panel.rect_size() * 0.25f;
            window->push_event(platform::mouse_move_event{.position = cursor});
            editor.pump();
            CHECK(math::vec2(block.screen_width, block.screen_height) == pixels);
            const math::vec2 mouse(block.input.mouse_x, block.input.mouse_y);
            CHECK(same_point(mouse, panel.rect_size() * 0.25f));
            CHECK(same_point(mouse * math::vec2(block.content_scale_x, block.content_scale_y), pixels * 0.25f));
            // The same pixel to the game UI.
            draw_placed(context, panel, scope, origin, size);
            CHECK(same_point(game_surface(context).to_surface(cursor), pixels * 0.25f));
            (void) editor.ok("play.stop");
        }
        ImGui::GetIO().DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
    }

    TEST_CASE("game_panel - the project's aspect ratio frames the picture at once, and scripts and the mouse with it") {
        editor_test::headless_editor editor = {};
        editor_context &context = editor.context();
        game_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        const math::vec2 origin(100.0f, 40.0f);
        const math::vec2 size(481.0f, 360.0f);
        const auto frame = [&]() {
            draw_placed(context, panel, scope, origin, size);
        };
        scripting::script_runtime *scripts = context.scripting();
        REQUIRE(scripts != nullptr);
        const conjure_frame_block &block = scripts->frame_block();
        REQUIRE(context.engine_context().window != nullptr);
        platform::null_backend *window = context.engine_context().window->as_null();
        REQUIRE(window != nullptr);

        frame();
        frame();
        const math::vec2 bodyMin = panel.rect_min();
        const math::vec2 bodySize = panel.rect_size();
        REQUIRE(bodySize.x == 481.0f);
        REQUIRE(bodySize.y < bodySize.x);
        (void) editor.ok("play.start");
        frame();
        CHECK(panel.rect_size() == bodySize);

        // Changed while the game runs: the next frame has it.
        const core::json::document square = core::json::object({{"aspect_ratio", "1:1"}});
        (void) editor.ok(
          "project.set_settings",
          core::json::object({{"settings", core::json::object({{"window", square}})}})
        );
        for (const f32 scale : {1.0f, 2.0f}) {
            CAPTURE(scale);
            ImGui::GetIO().DisplayFramebufferScale = ImVec2(scale, scale);
            frame();
            const math::vec2 pixels = bodySize * scale;
            const math::urect place = engine::framed_picture(math::uvec2(pixels), engine::aspect_ratio{1, 1});
            REQUIRE(place.x > 0);
            CHECK(same_point(panel.rect_min(), bodyMin + math::vec2(static_cast<f32>(place.x), 0.0f) / scale));
            CHECK(same_point(panel.rect_size(), math::vec2(bodySize.y)));
            const math::vec2 cursor = panel.rect_min() + panel.rect_size() * 0.25f;
            window->push_event(platform::mouse_move_event{.position = cursor});
            editor.pump();
            CHECK(math::uvec2(block.screen_width, block.screen_height) == math::uvec2(place.width, place.height));
            CHECK(same_point(math::vec2(block.input.mouse_x, block.input.mouse_y), panel.rect_size() * 0.25f));
            CHECK(game_surface(context).surfaceSize == math::vec2(static_cast<f32>(place.width)));
            CHECK(same_point(game_surface(context).to_surface(panel.rect_min()), math::vec2(0.0f)));
        }
        ImGui::GetIO().DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("game_panel - pixel previews give scripts and the HUD the same scaled pointer without a camera") {
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        const auto &block = CONJURE_REQUIRE_NOT_NULL(context.scripting()).frame_block();
        auto &events = CONJURE_REQUIRE_NOT_NULL(CONJURE_REQUIRE_NOT_NULL(context.engine_context().window).as_null());
        game_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        (void) editor.ok("editor.preferences.set", core::json::object({{"gameShape", "1920x1080"}}));
        (void) editor.ok("play.start");
        for (const auto scale : {1.0f, 2.0f}) {
            ImGui::GetIO().DisplayFramebufferScale = ImVec2(scale, scale);
            draw_placed(context, panel, scope, math::vec2(20.0f), math::vec2(480.0f, 380.0f));
            const auto point = panel.rect_min() + panel.rect_size() * 0.25f;
            events.push_event(platform::mouse_move_event{.position = point});
            editor.pump();
            CHECK(block.screen_width == 1920);
            CHECK(block.screen_height == 1080);
            const math::vec2 pixel(
              block.input.mouse_x * block.content_scale_x, block.input.mouse_y * block.content_scale_y
            );
            CHECK(same_point(pixel, math::vec2(480.0f, 270.0f)));
            CHECK(same_point(game_surface(context).to_surface(point), pixel));
            CHECK(same_point(context.engine().current_game_screen().to_pixels(point), pixel));
        }
        ImGui::GetIO().DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("game_panel - a panel resized during play is a resized screen to scripts from the next frame on") {
        // As a resized window is: what a game read once stays what it read, and the next frame has the new size.
        editor_test::headless_editor editor = {};
        editor_context &context = editor.context();
        game_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        scripting::script_runtime *scripts = context.scripting();
        REQUIRE(scripts != nullptr);
        const conjure_frame_block &block = scripts->frame_block();
        const auto screen = [&block]() {
            return math::vec2(block.screen_width, block.screen_height);
        };
        // Until the panel was open once there is no picture, so the screen is the editor's window.
        REQUIRE(context.engine_context().window != nullptr);
        panel.set_open(false);
        draw_placed(context, panel, scope, math::vec2(0.0f), math::vec2(480.0f, 360.0f));
        editor.pump();
        CHECK(screen() == math::vec2(context.engine_context().window->framebuffer_size()));
        panel.set_open(true);
        draw_placed(context, panel, scope, math::vec2(0.0f), math::vec2(480.0f, 360.0f));
        (void) editor.ok("play.start");
        editor.pump();
        const math::vec2 readAtStart = screen();
        CHECK(readAtStart == panel.rect_size());

        draw_placed(context, panel, scope, math::vec2(0.0f), math::vec2(300.0f, 500.0f));
        CHECK(screen() == readAtStart);
        editor.pump();
        CHECK(screen() == panel.rect_size());
        CHECK(readAtStart - screen() == math::vec2(180.0f, -140.0f));

        // Closed, the panel shows no picture; the game's screen stays the last one.
        const math::vec2 last = screen();
        panel.set_open(false);
        draw_placed(context, panel, scope, math::vec2(0.0f), math::vec2(300.0f, 500.0f));
        draw_placed(context, panel, scope, math::vec2(0.0f), math::vec2(300.0f, 500.0f));
        editor.pump();
        CHECK(screen() == last);
        (void) editor.ok("play.stop");
    }
#endif

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER

    TEST_CASE("game_panel - ratios fit the panel while a pixel preview keeps its camera target through resize") {
        editor_test::picture_editor fixture = {};
        fixture.use_window_renderer(true);
        editor_context &context = fixture.context();
        (void) fixture.add_camera("Main", core::json::document::object(), math::vec3(0.0f, 0.0f, 4.0f));
        fixture.end_frame();
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        game_panel panel = {};
        const auto frame = [&](f32 width) {
            draw_placed(context, panel, scope, math::vec2(0.0f), math::vec2(width, 380.0f));
            fixture.end_frame();
            const auto &drawn = CONJURE_REQUIRE_NOT_NULL(fixture.last_window_scene());
            REQUIRE(drawn.views.size() == 1);
            const auto &target = CONJURE_REQUIRE_NOT_NULL(fixture.window_renderer().get_render_target(
              drawn.views.front().target
            ));
            CHECK(context.engine().current_game_screen().pixels == target.size());
            return target.size();
        };
        const auto initial = frame(480.0f);
        (void) fixture.ok("editor.preferences.set", core::json::object({{"gameShape", "9:16"}}));
        const auto portrait = frame(480.0f);
        CHECK(portrait.y == initial.y);
        CHECK(portrait.x == engine::framed_picture(initial, {9, 16}).width);
        CHECK(panel.rect_min().x > body_rect(panel).min.x);
        (void) fixture.ok("play.start");
        (void) fixture.ok("editor.preferences.set", core::json::object({{"gameShape", "1920x1080"}}));
        CHECK(frame(480.0f) == math::uvec2(1920, 1080));
        CHECK(same_point(panel.rect_size(), math::vec2(480.0f, 270.0f)));
        (void) fixture.ok("play.pause");
        CHECK(frame(320.0f) == math::uvec2(1920, 1080));
        CHECK(same_point(panel.rect_size(), math::vec2(320.0f, 180.0f)));
        CHECK(game_surface(context).surfaceSize == math::vec2(1920.0f, 1080.0f));
        (void) fixture.ok("editor.preferences.set", core::json::object({{"gameShape", "free"}}));
        CHECK(frame(480.0f) == initial);
        (void) fixture.ok("play.stop");
    }

    TEST_CASE("game_panel - project framing inside a pixel preview rejects bar presses and keeps drags") {
        testing::temp_directory directory("editor_game_panel_nested");
        {
            std::ofstream project(directory.path() / "project.cnjr", std::ios::binary);
            project << R"({"schema_version": 1, "name": "framed", "window": {"aspect_ratio": "1:1"}})";
        }
        editor_test::picture_editor fixture(directory.path());
        fixture.use_window_renderer(true);
        editor_context &context = fixture.context();
        (void) fixture.add_camera("Main", core::json::document::object(), math::vec3(0.0f, 0.0f, 4.0f));
        fixture.end_frame();
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        game_panel panel = {};
        (void) fixture.ok("editor.preferences.set", core::json::object({{"gameShape", "1920x1080"}}));
        (void) fixture.ok("play.start");
        const auto frame = [&] {
            draw_placed(context, panel, scope, math::vec2(0.0f), math::vec2(480.0f, 400.0f));
            fixture.end_frame();
        };
        frame();
        const auto screen = context.engine().current_game_screen();
        REQUIRE(screen.pixels == math::uvec2(1080));
        REQUIRE(same_point(panel.rect_size(), math::vec2(270.0f)));
        const auto body = body_rect(panel);
        const auto centre = panel.rect_min() + panel.rect_size() * 0.5f;
        const auto inner = math::vec2(body.min.x + 12.0f, centre.y);
        const auto outer = math::vec2(centre.x, body.min.y + 8.0f);
        CHECK(same_point(screen.to_pixels(centre), math::vec2(540.0f)));
        CHECK_FALSE(screen.contains(inner));
        CHECK_FALSE(screen.contains(outer));
        auto &events = CONJURE_REQUIRE_NOT_NULL(CONJURE_REQUIRE_NOT_NULL(context.engine_context().window).as_null());
        const auto &input = CONJURE_REQUIRE_NOT_NULL(context.engine_context().input);
        const auto click = [&](math::vec2 pos, bool down) {
            scope.set_mouse(pos, down);
            platform::mouse_button_event button = {};
            button.button = platform::mouse_button::LEFT;
            button.action = down ? platform::button_action::PRESS : platform::button_action::RELEASE;
            events.push_event(platform::mouse_move_event{.position = pos});
            events.push_event(button);
            frame();
        };
        scope.set_mouse(centre, false);
        frame();
        frame();
        for (const auto bar : {inner, outer}) {
            // As a person's pointer does, it is over the bar for a frame before the press.
            scope.set_mouse(bar, false);
            events.push_event(platform::mouse_move_event{.position = bar});
            frame();
            click(bar, true);
            CHECK_FALSE(input.snapshot().is_mouse_button_pressed(platform::mouse_button::LEFT));
            click(bar, false);
        }
        click(centre, true);
        REQUIRE(input.snapshot().is_mouse_button_pressed(platform::mouse_button::LEFT));
        events.push_event(platform::mouse_move_event{.position = outer});
        scope.set_mouse(outer, true);
        frame();
        CHECK(input.snapshot().is_mouse_button_down(platform::mouse_button::LEFT));
        CHECK(input.snapshot().mousePosition == outer);
        click(outer, false);
        CHECK(input.snapshot().is_mouse_button_released(platform::mouse_button::LEFT));
        (void) fixture.ok("play.stop");
    }

    TEST_CASE("game_panel - while playing the GAME surface maps onto the target the picture drew") {
        editor_test::picture_editor fixture = {};
        fixture.use_window_renderer(true);
        editor_context &context = fixture.context();
        (void) fixture.add_camera("Main", core::json::document::object(), math::vec3(0.0f, 0.0f, 4.0f));
        fixture.end_frame();
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        game_panel panel = {};
        (void) fixture.ok("play.start");
        const auto frame = [&](const math::vec2 &size) {
            draw_placed(context, panel, scope, math::vec2(0.0f), size);
            fixture.end_frame();
        };
        // The pixels of the target the game camera was drawn into in the last frame.
        const auto drawn_target = [&fixture]() -> math::vec2 {
            const renderer::render_scene *drawn = fixture.last_window_scene();
            REQUIRE(drawn != nullptr);
            REQUIRE(drawn->views.size() == 1);
            const renderer::render_target *target = fixture.window_renderer().get_render_target(drawn->views[0].target);
            REQUIRE(target != nullptr);
            return math::vec2(target->size());
        };
        frame(math::vec2(640.0f, 360.0f));
        REQUIRE(panel.status() == game_view_status::CAMERA);
        const math::vec2 first = drawn_target();
        engine::game_ui_surface surface = game_surface(context);
        REQUIRE(surface.mode == engine::game_ui_surface_mode::PICTURE);
        CHECK(surface.surfaceSize == first);
        CHECK(same_point(surface.to_surface(panel.rect_min() + panel.rect_size()), first));

        // Resized with the left button down (a splitter dragged off the picture), the target takes the new size in
        // the same frame and the surface with it, so the picture is never stretched over the new rectangle.
        scope.set_mouse(math::vec2(790.0f, 590.0f), true);
        frame(math::vec2(500.0f, 300.0f));
        const math::vec2 resized = drawn_target();
        CHECK(resized != first);
        // The window also holds the tab. Its body alone is the picture at this fixture's 1:1 scale.
        CHECK(resized == panel.rect_size());
        CHECK(first - resized == math::vec2(140.0f, 60.0f));
        surface = game_surface(context);
        CHECK(surface.windowRect == math::rect{panel.rect_min(), panel.rect_min() + panel.rect_size()});
        CHECK(surface.surfaceSize == resized);
        CHECK(same_point(surface.to_surface(panel.rect_min() + panel.rect_size()), resized));

        // Released, nothing changes: the target already has the panel's size.
        scope.set_mouse(math::vec2(790.0f, 590.0f), false);
        frame(math::vec2(500.0f, 300.0f));
        CHECK(drawn_target() == resized);
        CHECK(game_surface(context).surfaceSize == resized);
        (void) fixture.ok("play.stop");
    }

    TEST_CASE("game_panel - shows the game camera every frame it is drawn, from a target of the panel's size") {
        editor_test::picture_editor fixture = {};
        fixture.use_window_renderer(true);
        editor_context &context = fixture.context();
        const std::string side = fixture.add_camera(
          "Side",
          core::json::object({{"isMain", false}, {"priority", 9}}),
          math::vec3(-7.0f, 0.0f, 0.0f)
        );
        const std::string main = fixture.add_camera(
          "Main",
          core::json::object({{"priority", 1}}),
          math::vec3(0.0f, 0.0f, 4.0f)
        );
        fixture.end_frame();
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        game_panel panel = {};
        for (int frame = 0; frame < 3; ++frame) {
            draw_pinned(context, panel, scope, math::vec2(640.0f, 360.0f));
            fixture.end_frame();
        }
        CHECK(panel.status() == game_view_status::CAMERA);
        CHECK(panel.views_submitted() == 3);
        CHECK(panel.pictures_drawn() == 3);
        // The picture itself: its own texture, drawn over the panel's rectangle.
        CHECK(panel.shown_texture() != 0);
        CHECK(draws_picture(panel));
        const renderer::render_scene *drawn = fixture.last_window_scene();
        REQUIRE(drawn != nullptr);
        REQUIRE(drawn->views.size() == 1);
        // view.screenshot's "game": the main camera, as the runtime presents it (with the game's debug lines).
        CHECK(drawn->views[0].cameraPosition.z == doctest::Approx(4.0f));
        CHECK(has_flag(drawn->views[0].flags, renderer::view_flags::DRAW_DEBUG));
        const renderer::render_target *target = fixture.window_renderer().get_render_target(drawn->views[0].target);
        REQUIRE(target != nullptr);
        CHECK(target->size().x == static_cast<u32>(std::lround(panel.rect_size().x)));
        CHECK(target->size().y == static_cast<u32>(std::lround(panel.rect_size().y)));

        // Without a camera nothing is drawn, without a scene neither.
        (void) fixture.ok("entity.destroy", core::json::object({{"entity", side}}));
        (void) fixture.ok("entity.destroy", core::json::object({{"entity", main}}));
        fixture.end_frame();
        draw_pinned(context, panel, scope, math::vec2(640.0f, 360.0f));
        fixture.end_frame();
        CHECK(panel.status() == game_view_status::NO_CAMERA);
        CHECK(panel.views_submitted() == 3);
        CHECK(panel.pictures_drawn() == 3);
        CHECK_FALSE(draws_picture(panel));
        context.set_scene_state(false, "");
        draw_pinned(context, panel, scope, math::vec2(640.0f, 360.0f));
        fixture.end_frame();
        CHECK(panel.status() == game_view_status::NO_SCENE);
        CHECK(panel.pictures_drawn() == 3);
    }

    TEST_CASE("game_panel - a framed picture lies between black bars, over which the game has the mouse but no press") {
        testing::temp_directory directory("editor_game_panel_framed");
        {
            std::ofstream project(directory.path() / "project.cnjr", std::ios::binary);
            project << R"({"schema_version": 1, "name": "framed", "window": {"aspect_ratio": "9:16"}})";
        }
        editor_test::picture_editor fixture(directory.path());
        fixture.use_window_renderer(true);
        editor_context &context = fixture.context();
        REQUIRE(context.project() != nullptr);
        (void) fixture.add_camera("Main", core::json::document::object(), math::vec3(0.0f, 0.0f, 4.0f));
        fixture.end_frame();
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        game_panel panel = {};
        const auto frame = [&]() {
            draw_pinned(context, panel, scope);
            fixture.end_frame();
        };
        frame();
        REQUIRE(panel.status() == game_view_status::CAMERA);
        const math::rect body = body_rect(panel);
        const math::vec2 pictureMax = panel.rect_min() + panel.rect_size();
        CHECK(panel.rect_min().x > body.min.x + 100.0f);
        CHECK(pictureMax.x < body.max.x - 100.0f);
        CHECK(panel.rect_min().y == body.min.y);
        CHECK(pictureMax.y == body.max.y);

        // The target has the picture's size, the picture its place, and black goes from edge to edge of the panel.
        CHECK(draws_picture(panel));
        const renderer::render_scene *drawn = fixture.last_window_scene();
        REQUIRE(drawn != nullptr);
        REQUIRE(drawn->views.size() == 1);
        CHECK(drawn->views[0].viewport.is_empty());
        const renderer::render_target *target = fixture.window_renderer().get_render_target(drawn->views[0].target);
        REQUIRE(target != nullptr);
        CHECK(math::vec2(target->size()) == panel.rect_size());
        const ImGuiWindow *window = ImGui::FindWindowByName(std::string(panel.window_name()).c_str());
        const kit::rect whole = kit::rect{body.min, body.max};
        const kit::rect black = editor_test::drawn_in(window, theme_colour{0, 0, 0, 255}, whole);
        CHECK(black.min == whole.min);
        CHECK(black.max == whole.max);

        // The play border is the panel's, not the picture's.
        (void) fixture.ok("play.start");
        frame();
        const kit::rect border = editor_test::drawn_in(window, context.themes().active().colours.play, whole);
        CHECK(border.min.x < body.min.x + 4.0f);
        CHECK(border.max.x > body.max.x - 4.0f);

        // The mouse is the game's over the bars too, as in the exported game's window, and nowhere while editing.
        const math::vec2 centre = body.center();
        const math::vec2 bar(body.min.x + 20.0f, centre.y);
        const auto mouse = [&](const math::vec2 &position, bool down) {
            scope.set_mouse(position, down);
            frame();
            frame();
            return panel.routes_mouse_to_game();
        };
        CHECK(mouse(centre, false));
        CHECK(mouse(bar, false));
        CHECK(mouse(centre, true));
        CHECK(mouse(bar, true));
        CHECK(mouse(bar, false));

        // A press in a bar focuses the panel.
        ImGui::SetWindowFocus(nullptr);
        CHECK(mouse(bar, false));
        CHECK_FALSE(panel.routes_keyboard_to_game());
        CHECK(mouse(bar, true));
        CHECK(panel.routes_keyboard_to_game());
        CHECK(mouse(bar, false));

        // The window's events over a bar: the game gets the move, and the press only while it holds the cursor.
        REQUIRE(context.engine_context().input != nullptr);
        REQUIRE(context.engine_context().window != nullptr);
        platform::null_backend *events = context.engine_context().window->as_null();
        REQUIRE(events != nullptr);
        const platform::input &input = *context.engine_context().input;
        const auto pressed_at = [&](const math::vec2 &position) {
            platform::mouse_button_event button = {};
            button.button = platform::mouse_button::LEFT;
            button.action = platform::button_action::PRESS;
            events->push_event(platform::mouse_move_event{.position = position});
            events->push_event(button);
            frame();
            CHECK(input.snapshot().mousePosition == position);
            const bool pressed = input.snapshot().is_mouse_button_pressed(platform::mouse_button::LEFT);
            button.action = platform::button_action::RELEASE;
            events->push_event(button);
            frame();
            return pressed;
        };
        CHECK_FALSE(pressed_at(bar));
        CHECK(pressed_at(centre));
        CONJURE_REQUIRE_OK(events->set_cursor_mode(platform::cursor_mode::DISABLED));
        CHECK(pressed_at(bar));
        CONJURE_REQUIRE_OK(events->set_cursor_mode(platform::cursor_mode::NORMAL));

        // Paused, the mouse is the editor's, and nothing of the game's is in its way.
        (void) fixture.ok("play.pause");
        CHECK_FALSE(mouse(bar, false));
        CHECK(pressed_at(bar));
        (void) fixture.ok("play.stop");
    }

    TEST_CASE("game_panel - the picture lies on black, never on the theme's viewport backdrop") {
        editor_test::picture_editor fixture = {};
        fixture.use_window_renderer(true);
        editor_context &context = fixture.context();
        (void) fixture.add_camera("Main", core::json::document::object(), math::vec3(0.0f, 0.0f, 4.0f));
        fixture.end_frame();
        // Deep Ocean's backdrop is a radial glow, whose stops would show if the panel took it.
        context.user_settings().activeTheme = "Deep Ocean";
        context.sync_themes();
        const theme_fill &backdrop = context.themes().active().chrome.viewportBackdrop;
        REQUIRE(backdrop.kind == theme_fill_kind::RADIAL);
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        game_panel panel = {};
        draw_pinned(context, panel, scope);
        REQUIRE(panel.status() == game_view_status::CAMERA);
        REQUIRE(panel.pictures_drawn() == 1);
        const ImGuiWindow *window = ImGui::FindWindowByName(std::string(panel.window_name()).c_str());
        REQUIRE(window != nullptr);
        CHECK(editor_test::count_vertices(window, theme_colour{0, 0, 0, 255}) >= 4);
        for (const theme_gradient_stop &stop : backdrop.stops) {
            CAPTURE(to_string(stop.colour));
            CHECK(editor_test::count_vertices(window, stop.colour) == 0);
        }
        fixture.end_frame();
    }

    TEST_CASE("game_panel - its view follows the Scene panel's, so neither moves when a tab is hidden") {
        editor_test::picture_editor fixture = {};
        fixture.use_window_renderer(true);
        editor_context &context = fixture.context();
        (void) fixture.add_camera("Main", core::json::document::object(), math::vec3(0.0f, 0.0f, 4.0f));
        (void) fixture.ok(
          "view.set_camera",
          core::json::object({
            {"position", core::json::array({0.0f, 0.0f, 10.0f})},
            {"target", core::json::array({0.0f, 0.0f, 0.0f})},
          })
        );
        fixture.end_frame();
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        // The Scene and Game panels draw with the widget kit (04b 3.16.3), in a kit frame as the editor layer brackets
        // them.
        editor_test::ui_kit uiKit;
        viewport_panel scenePanel = {};
        game_panel gamePanel = {};
        // One frame as the workspace runs it: every panel's update, then the visible ones draw.
        const auto frame = [&](bool sceneVisible, bool gameVisible) {
            scenePanel.update(context);
            gamePanel.update(context);
            scope.begin_frame();
            {
                const editor_test::kit_frame kitFrame(context);
                ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
                ImGui::SetNextWindowSize(ImVec2(400.0f, 300.0f), ImGuiCond_Always);
                if (sceneVisible) {
                    scenePanel.draw(context);
                }
                ImGui::SetNextWindowPos(ImVec2(400.0f, 0.0f), ImGuiCond_Always);
                ImGui::SetNextWindowSize(ImVec2(400.0f, 300.0f), ImGuiCond_Always);
                if (gameVisible) {
                    gamePanel.draw(context);
                }
            }
            scope.end_frame();
            fixture.end_frame();
        };
        // The views of the last frame in their order, by the camera's distance along z (editor 10, game 4).
        const auto cameras = [&fixture]() {
            std::vector<long> depths = {};
            for (const renderer::render_view &view : fixture.last_window_scene()->views) {
                depths.push_back(std::lround(view.cameraPosition.z));
            }
            return depths;
        };
        // The Scene panel needs one frame to learn its rectangle; from then on the editor camera comes first.
        frame(true, true);
        CHECK(cameras() == std::vector<long>{4});
        frame(true, true);
        CHECK(cameras() == std::vector<long>{10, 4});
        // The Game tab in front: the Scene's view keeps the first place, the game camera the second.
        frame(false, true);
        CHECK(cameras() == std::vector<long>{10, 4});
        CHECK(scenePanel.views_submitted() == 2);
        CHECK(scenePanel.pictures_drawn() == 1);
        // The Scene tab in front: a hidden Game tab draws nothing.
        frame(true, false);
        CHECK(cameras() == std::vector<long>{10});
        CHECK(gamePanel.views_submitted() == 3);
        // A closed Scene panel draws nothing either; the game camera is then the only view.
        scenePanel.set_open(false);
        frame(false, true);
        CHECK(cameras() == std::vector<long>{4});
        CHECK(scenePanel.views_submitted() == 3);
    }

    TEST_CASE("game_panel - its picture is display-referred RGBA8_UNORM, the Scene panel's keeps RGBA8_SRGB") {
        // docs/design/19_ui_system.md 13.3: the Game panel shows what the game shows, in the runtime swapchain's
        // format, where a game's UI can draw after the blit; the Scene panel draws no game UI.
        editor_test::picture_editor fixture = {};
        fixture.use_window_renderer(true);
        editor_context &context = fixture.context();
        (void) fixture.add_camera("Main", core::json::document::object(), math::vec3(0.0f, 0.0f, 4.0f));
        (void) fixture.ok(
          "view.set_camera",
          core::json::object({
            {"position", core::json::array({0.0f, 0.0f, 10.0f})},
            {"target", core::json::array({0.0f, 0.0f, 0.0f})},
          })
        );
        fixture.end_frame();
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        viewport_panel scenePanel = {};
        game_panel gamePanel = {};
        // The Scene panel needs one frame to learn its rectangle, so the second frame draws both pictures.
        for (int frame = 0; frame < 2; ++frame) {
            scenePanel.update(context);
            gamePanel.update(context);
            scope.begin_frame();
            {
                const editor_test::kit_frame kitFrame(context);
                ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
                ImGui::SetNextWindowSize(ImVec2(400.0f, 300.0f), ImGuiCond_Always);
                scenePanel.draw(context);
                ImGui::SetNextWindowPos(ImVec2(400.0f, 0.0f), ImGuiCond_Always);
                ImGui::SetNextWindowSize(ImVec2(400.0f, 300.0f), ImGuiCond_Always);
                gamePanel.draw(context);
            }
            scope.end_frame();
            fixture.end_frame();
        }
        const renderer::render_scene *drawn = fixture.last_window_scene();
        REQUIRE(drawn != nullptr);
        REQUIRE(drawn->views.size() == 2);
        // By the camera's distance along z: the editor camera at 10 (the Scene panel), the game camera at 4.
        const renderer::render_view &sceneView = drawn->views[0];
        const renderer::render_view &gameView = drawn->views[1];
        REQUIRE(std::lround(sceneView.cameraPosition.z) == 10);
        REQUIRE(std::lround(gameView.cameraPosition.z) == 4);
        const renderer::render_target *sceneTarget = fixture.window_renderer().get_render_target(sceneView.target);
        const renderer::render_target *gameTarget = fixture.window_renderer().get_render_target(gameView.target);
        REQUIRE(sceneTarget != nullptr);
        REQUIRE(gameTarget != nullptr);
        CHECK(sceneTarget->desc().colourFormat == rhi::texture_format::RGBA8_SRGB);
        CHECK(gameTarget->desc().colourFormat == rhi::texture_format::RGBA8_UNORM);
        // The picture is still shown: a UNORM target is a texture ImGui draws as it is.
        CHECK(gamePanel.shown_texture() != 0);
        CHECK(draws_picture(gamePanel));
    }

    TEST_CASE("game_panel - a screenshot in flight queues its view before the Scene and Game panels' views") {
        // The editor's frame layer ticks the context (requests, then screenshots) before the UI layer's panels, so
        // a view.screenshot from a protocol client or --exec takes the first view while it waits.
        editor_test::picture_editor fixture = {};
        fixture.use_window_renderer(true);
        editor_context &context = fixture.context();
        (void) fixture.add_camera("Main", core::json::object({{"isMain", true}}), math::vec3(0.0f, 0.0f, 4.0f));
        (void) fixture.add_camera("Shot", core::json::document::object(), math::vec3(0.0f, 0.0f, 7.0f));
        (void) fixture.ok(
          "view.set_camera",
          core::json::object({
            {"position", core::json::array({0.0f, 0.0f, 10.0f})},
            {"target", core::json::array({0.0f, 0.0f, 0.0f})},
          })
        );
        fixture.end_frame();
        context.screenshots().set_backend(make_renderer_screenshot_backend(context, fixture.window_renderer()));
        std::optional<protocol_response> answer = std::nullopt;
        const u32 client = context.events().register_client({});
        context.register_response_sink(client, [&answer](const protocol_response &response) {
            answer = response;
        });
        const testing::temp_directory directory = {};
        protocol_request request = {};
        request.id = make_id(1);
        request.command = "view.screenshot";
        request.args = core::json::object({
          {"path", (directory.path() / "shot.png").generic_string()},
          {"camera", "Shot"},
          {"width", 64},
          {"height", 64},
          {"waitFrames", 2},
        });
        request.clientId = client;

        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        viewport_panel scenePanel = {};
        game_panel gamePanel = {};
        // One frame as the editor runs it: the tick first (a request that arrived is dispatched in it), then every
        // panel's update, then the panels draw.
        const auto frame = [&](bool sendRequest) {
            if (sendRequest) {
                CHECK_FALSE(context.dispatcher().dispatch(request).has_value());
            }
            context.tick();
            scenePanel.update(context);
            gamePanel.update(context);
            scope.begin_frame();
            {
                const editor_test::kit_frame kitFrame(context);
                ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
                ImGui::SetNextWindowSize(ImVec2(400.0f, 300.0f), ImGuiCond_Always);
                scenePanel.draw(context);
                ImGui::SetNextWindowPos(ImVec2(400.0f, 0.0f), ImGuiCond_Always);
                ImGui::SetNextWindowSize(ImVec2(400.0f, 300.0f), ImGuiCond_Always);
                gamePanel.draw(context);
            }
            scope.end_frame();
            fixture.end_frame(false);
        };
        // The views of the last frame in their order, by the camera's distance along z (Shot 7, editor 10, game 4).
        const auto cameras = [&fixture]() {
            std::vector<long> depths = {};
            for (const renderer::render_view &view : fixture.last_window_scene()->views) {
                depths.push_back(std::lround(view.cameraPosition.z));
            }
            return depths;
        };
        frame(false);
        frame(false);
        REQUIRE(cameras() == std::vector<long>{10, 4});

        // The frame the request arrives in and every frame it waits: the screenshot's view first.
        frame(true);
        REQUIRE(context.screenshots().pending_count() == 1);
        CHECK(cameras() == std::vector<long>{7, 10, 4});
        // waitFrames 2: every frame it still waits keeps its view first, and the frame of the capture has none.
        u32 waitingFrames = 0;
        for (u32 frames = 0; frames < 10 && context.screenshots().pending_count() == 1; ++frames) {
            frame(false);
            if (context.screenshots().pending_count() == 1) {
                CHECK(cameras() == std::vector<long>{7, 10, 4});
                ++waitingFrames;
            }
        }
        CHECK(waitingFrames >= 1);
        REQUIRE(context.screenshots().pending_count() == 0);
        CHECK(cameras() == std::vector<long>{10, 4});
        // The PNG is written on a job-system worker, and a later frame hands the reply over: the wait is bounded by
        // time, not by frames (code sweep FT2).
        (void) editor_test::step_until([&frame]() { frame(false); }, [&answer]() { return answer.has_value(); });
        REQUIRE(answer.has_value());
        CHECK_MESSAGE(answer->ok, answer->errorMessage);
        CHECK(cameras() == std::vector<long>{10, 4});
        context.unregister_response_sink(client);
        context.events().unregister_client(client);
    }

    TEST_CASE("game_panel - resizing during Play adds only layout and paint in the growing frame") {
        check_game_growth(true, 1.0f, false);
        check_game_growth(false, 1.5f, false);
    }

    TEST_CASE("game_panel - the HUD over a camera reaches the new edges immediately [gpu]") {
        CONJURE_TEST_REQUIRE(testing::precondition::SOFTWARE_GPU_ADAPTER);
        check_game_growth(true, 1.0f, true);
    }

    TEST_CASE("game_panel - the HUD alone fills the enlarged picture immediately [gpu]") {
        CONJURE_TEST_REQUIRE(testing::precondition::SOFTWARE_GPU_ADAPTER);
        check_game_growth(false, 1.0f, true);
    }

    TEST_CASE("game_panel - the first enlarged frame fills every edge at 150 percent [gpu]") {
        CONJURE_TEST_REQUIRE(testing::precondition::SOFTWARE_GPU_ADAPTER);
        check_game_growth(true, 1.5f, true);
        check_game_growth(false, 1.5f, true);
    }

    TEST_CASE("game_panel - with no camera the game UI draws on the kept target, cleared, and no notice shows") {
        // docs/design/19_ui_system.md 13.18: a title or menu scene has no camera; the game UI is its whole picture.
        editor_test::headless_editor editor(editor_test::offscreen_options(editor_test::HUD_PROJECT_JSON));
        editor_test::add_hud(editor);
        editor_context &context = editor.context();
        renderer::renderer *engineRenderer = context.renderer();
        REQUIRE(engineRenderer != nullptr);
        const std::string camera = editor.create_entity("Main");
        (void) editor.ok("component.add", core::json::object({{"entity", camera}, {"type", "camera"}}));
        game_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        const auto frame = [&]() {
            draw_placed(context, panel, scope, math::vec2(0.0f), math::vec2(480.0f, 360.0f));
            editor.pump(1);
        };
        const auto counter = [&editor](std::string_view name) {
            const core::json::document stats = editor.ok("profiler.frame_stats");
            return stats.root()["renderer"][name].as_i64(-1);
        };
        const auto notice_shown = []() {
            for (const kit::record_item &item : kit::current()->record().items()) {
                if (item.kind == kit::widget_kind::EMPTY_STATE) {
                    return true;
                }
            }
            return false;
        };
        (void) editor.ok("play.start");
        editor_test::show_hud(editor);

        // With the camera, the game UI draws over the camera's picture, after the blit: no UI-only view.
        frame();
        frame();
        REQUIRE(panel.status() == game_view_status::CAMERA);
        const u64 target = game_surface(context).pictureTarget;
        CHECK(target != 0);
        CHECK(counter("viewsRendered") == 1);
        CHECK(counter("uiListsDrawn") == 1);
        CHECK(counter("uiOnlyViews") == 0);
        CHECK(context.engine().game_ui_has_list());

        // The camera goes during play: the panel keeps its target and hands it on, the game UI draws on it alone,
        // and the picture shows instead of the notice, the status still NO_CAMERA.
        (void) editor.ok("component.remove", core::json::object({{"entity", camera}, {"type", "camera"}}));
        frame();
        frame();
        CHECK(panel.status() == game_view_status::NO_CAMERA);
        const engine::game_ui_surface surface = game_surface(context);
        CHECK(surface.mode == engine::game_ui_surface_mode::PICTURE);
        CHECK(surface.pictureTarget == target);
        CHECK(engineRenderer->get_render_target(renderer::render_target_id::from_u64(target)) != nullptr);
        CHECK(counter("viewsRendered") == 0);
        CHECK(counter("uiListsDrawn") == 1);
        CHECK(counter("uiListsRefused") == 0);
        CHECK(counter("uiOnlyViews") == 1);
        CHECK_FALSE(notice_shown());

        // The Scene panel's view into its own target is no view of the game picture: the UI-only view stays.
        scene_view sceneView = {};
        CONJURE_REQUIRE_OK(sceneView.ensure(*engineRenderer, math::uvec2(64, 64)));
        sceneView.submit(make_editor_camera_view(editor_camera{}, sceneView.target(), true));
        frame();
        CHECK(counter("viewsRendered") == 1);
        CHECK(counter("uiOnlyViews") == 1);
        sceneView.release();

        // Stopped, the game UI is gone with the game.
        (void) editor.ok("play.stop");
        frame();
        frame();
        CHECK_FALSE(context.engine().game_ui_has_list());
        CHECK(counter("uiListsDrawn") == 0);
        CHECK(counter("uiOnlyViews") == 0);
    }

    TEST_CASE("game_panel - a screenshot of a game with no camera reads the panel's picture and follows it") {
        // docs/design/19_ui_system.md 13.18: with a Game panel the game UI's picture is the panel's; the screenshot
        // backend reads that target, at its size, and leaves it to the panel.
        editor_test::headless_editor editor(editor_test::offscreen_options(editor_test::HUD_PROJECT_JSON));
        editor_test::add_hud(editor);
        editor_context &context = editor.context();
        renderer::renderer *engineRenderer = context.renderer();
        REQUIRE(engineRenderer != nullptr);
        context.screenshots().set_backend(make_renderer_screenshot_backend(context, *engineRenderer));
        const std::string camera = editor.create_entity("Main");
        (void) editor.ok("component.add", core::json::object({{"entity", camera}, {"type", "camera"}}));
        game_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        const auto frame = [&]() {
            draw_placed(context, panel, scope, math::vec2(0.0f), math::vec2(480.0f, 360.0f));
            editor.pump(1);
        };
        const auto args = [&editor](std::string_view name, i64 waitFrames) {
            const std::filesystem::path path = editor.project_directory() / "shots" / name;
            return core::json::object(
              {{"path", path.generic_string()}, {"camera", "game"}, {"waitFrames", waitFrames}}
            );
        };
        (void) editor.ok("play.start");
        editor_test::show_hud(editor);
        frame();
        (void) editor.ok("component.remove", core::json::object({{"entity", camera}, {"type", "camera"}}));
        frame();
        frame();
        REQUIRE(panel.status() == game_view_status::NO_CAMERA);
        const engine::game_ui_surface shown = game_surface(context);
        REQUIRE(shown.mode == engine::game_ui_surface_mode::PICTURE);
        const renderer::render_target_id picture = renderer::render_target_id::from_u64(shown.pictureTarget);
        const renderer::render_target *target = engineRenderer->get_render_target(picture);
        REQUIRE(target != nullptr);
        const math::uvec2 pictureSize = target->size();

        // The picture is the panel's target at its size, not the request's, and it stays the panel's.
        const core::json::document shot = editor.ok("view.screenshot", args("panel.png", 0));
        CHECK(shot.root()["width"].as_i64() == pictureSize.x);
        CHECK(shot.root()["height"].as_i64() == pictureSize.y);
        CHECK(game_surface(context).pictureTarget == shown.pictureTarget);
        CHECK(engineRenderer->get_render_target(picture) != nullptr);
        CHECK(engineRenderer->stats().uiListsRefused == 0);

        // A picture the GAME surface names while the request waits is the one read.
        scene_view other = {};
        CONJURE_REQUIRE_OK(other.ensure(*engineRenderer, math::uvec2(64, 48), rhi::texture_format::RGBA8_UNORM));
        editor_test::parked_client client(editor);
        REQUIRE_FALSE(client.dispatch("view.screenshot", args("moved.png", 2)).has_value());
        engine::game_ui_surface moved = engine::make_game_ui_surface(shown.windowRect, math::vec2(64.0f, 48.0f));
        moved.pictureTarget = other.target().to_u64();
        context.engine().set_game_ui_surface(moved);
        const protocol_response followed = client.wait();
        REQUIRE(followed.ok);
        CHECK(followed.result.root()["width"].as_i64() == 64);
        CHECK(followed.result.root()["height"].as_i64() == 48);
        other.release();

        // A hidden panel, or one without a target yet, leaves the game UI no picture to take. The first update()
        // closes the frame the panel last drew in; the second finds a frame it was not drawn in.
        panel.update(context);
        panel.update(context);
        REQUIRE(game_surface(context).mode == engine::game_ui_surface_mode::HIDDEN);
        CHECK(editor.fail("view.screenshot", args("hidden.png", 0)) == protocol_error_code::NOT_AVAILABLE);
        context.engine().set_game_ui_surface(engine::make_game_ui_surface(shown.windowRect, shown.surfaceSize));
        CHECK(editor.fail("view.screenshot", args("none.png", 0)) == protocol_error_code::NOT_AVAILABLE);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("game_panel - a game with no camera from its start gets a target its game UI draws on") {
        editor_test::headless_editor editor(editor_test::offscreen_options(editor_test::HUD_PROJECT_JSON));
        editor_test::add_hud(editor);
        editor_context &context = editor.context();
        game_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        // Editing with no camera there is no game: no target.
        draw_placed(context, panel, scope, math::vec2(0.0f), math::vec2(480.0f, 360.0f));
        editor.pump(1);
        CHECK(game_surface(context).pictureTarget == 0);
        (void) editor.ok("play.start");
        editor_test::show_hud(editor);
        for (int frame = 0; frame < 2; ++frame) {
            draw_placed(context, panel, scope, math::vec2(0.0f), math::vec2(480.0f, 360.0f));
            editor.pump(1);
        }
        CHECK(panel.status() == game_view_status::NO_CAMERA);
        CHECK(panel.views_submitted() == 0);
        const engine::game_ui_surface first = game_surface(context);
        REQUIRE(first.pictureTarget != 0);
        const core::json::document stats = editor.ok("profiler.frame_stats");
        CHECK(stats.root()["renderer"]["uiOnlyViews"].as_i64(-1) == 1);
        CHECK(stats.root()["renderer"]["uiListsRefused"].as_i64(-1) == 0);

        // The target follows the panel's size, as a camera's picture does, and the GAME surface with it.
        renderer::renderer *engineRenderer = context.renderer();
        REQUIRE(engineRenderer != nullptr);
        const renderer::render_target *before =
          engineRenderer->get_render_target(renderer::render_target_id::from_u64(first.pictureTarget));
        REQUIRE(before != nullptr);
        const math::uvec2 firstSize = before->size();
        for (int frame = 0; frame < 2; ++frame) {
            draw_placed(context, panel, scope, math::vec2(0.0f), math::vec2(320.0f, 240.0f));
            editor.pump(1);
        }
        const engine::game_ui_surface resized = game_surface(context);
        const renderer::render_target *after =
          engineRenderer->get_render_target(renderer::render_target_id::from_u64(resized.pictureTarget));
        REQUIRE(after != nullptr);
        CHECK(after->size() != firstSize);
        CHECK(math::vec2(after->size()) == resized.surfaceSize);
        (void) editor.ok("play.stop");
    }

#endif

    TEST_CASE("game_panel - its tab shows its title alone, no icon") {
        const game_panel panel = {};
        CHECK(panel.icon().empty());
    }

    TEST_CASE("game_panel - without a scene or a camera an empty state says why, over the picture's place") {
        const auto empty_line = []() -> std::string {
            for (const kit::record_item &item : kit::current()->record().items()) {
                if (item.kind == kit::widget_kind::EMPTY_STATE) {
                    return std::string(kit::current()->record().text_of(item));
                }
            }
            return {};
        };
        SUBCASE("no scene") {
            editor_test::headless_editor_options options = {};
            options.withScene = false;
            editor_test::headless_editor editor(options);
            game_panel panel = {};
            imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
            editor_test::ui_kit uiKit;
            draw_pinned(editor.context(), panel, scope);
            draw_pinned(editor.context(), panel, scope);
            CHECK(empty_line() == "No scene is open");
            // The picture is still the panel's input surface, from edge to edge.
            const kit::record_item *picture = kit::current()->record().find("game_surface");
            REQUIRE(picture != nullptr);
            CHECK(picture->kind == kit::widget_kind::PICTURE);
            CHECK(picture->bounds.min.x == doctest::Approx(panel.rect_min().x));
            CHECK(picture->bounds.width() == doctest::Approx(panel.rect_size().x));
        }
        SUBCASE("no camera, then one") {
            editor_test::headless_editor editor = {};
            game_panel panel = {};
            imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
            editor_test::ui_kit uiKit;
            draw_pinned(editor.context(), panel, scope);
            draw_pinned(editor.context(), panel, scope);
            CHECK(panel.status() == game_view_status::NO_CAMERA);
            CHECK(empty_line() == "No camera shows the game: give an enabled entity a camera component");
            const std::string camera = editor.create_entity("Camera");
            (void) editor.ok("component.add", core::json::object({{"entity", camera}, {"type", "camera"}}));
            editor.pump(2);
            draw_pinned(editor.context(), panel, scope);
            CHECK(panel.status() == game_view_status::CAMERA);
            CHECK(empty_line().empty());
        }
    }

    TEST_CASE("game_panel - the picture fills the panel from edge to edge and never scrolls") {
        editor_test::headless_editor editor = {};
        game_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        draw_pinned(editor.context(), panel, scope);
        draw_pinned(editor.context(), panel, scope);
        const ImGuiWindow *window = ImGui::FindWindowByName(std::string(panel.window_name()).c_str());
        REQUIRE(window != nullptr);
        CHECK(panel.rect_min().x == doctest::Approx(window->InnerRect.Min.x));
        CHECK(panel.rect_min().x + panel.rect_size().x == doctest::Approx(window->InnerRect.Max.x));
        CHECK(window->ScrollMax.y == doctest::Approx(0.0f));
        CHECK((window->Flags & ImGuiWindowFlags_NoScrollWithMouse) != 0);
    }

    TEST_CASE("game_panel - zero canary vertices and zero stock items in every built-in theme at 100 and 150 % "
      "[kit_conformance]") {
        editor_test::headless_editor editor = {};
        game_panel panel = {};
        imgui_frame_scope scope(math::vec2(800.0f, 600.0f));
        editor_test::ui_kit uiKit;
        draw_pinned(editor.context(), panel, scope);
        kit_test::kit_probe_scope probe;
        // Editing without a camera (the empty state), then paused (the play border).
        for (const bool paused : {false, true}) {
            if (paused) {
                (void) editor.ok("play.start");
                (void) editor.ok("play.pause");
            }
            for (const std::string_view name : kit_test::builtin_theme_names()) {
                editor.context().user_settings().activeTheme = std::string(name);
                editor.context().sync_themes();
                REQUIRE(editor.context().themes().active().name == name);
                for (const f32 scale : {1.0f, 1.5f}) {
                    CAPTURE(paused);
                    CAPTURE(name);
                    CAPTURE(scale);
                    uiKit.kit().apply_theme(editor.context().themes().active(), scale);
                    draw_pinned(editor.context(), panel, scope);
                    probe.reset();
                    draw_pinned(editor.context(), panel, scope);
                    CHECK(kit_test::canary_vertices() == 0);
                    CHECK(probe.stock_items() == 0);
                    CHECK(probe.stock_labels().empty());
                    CHECK(probe.kit_items() > 0);
                    CHECK(uiKit.kit().canary_warnings() == 0);
                }
            }
        }
        (void) editor.ok("play.stop");
    }
}
