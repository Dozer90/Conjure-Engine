#include "conjure/testing/doctest.h"

#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"
#include "conjure/testing/test_environment.h"
#include "engine_test_support.h"

#include "engine/subsystems/ui_subsystem.h"

#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_manager.h"
#include "conjure/assets/asset_ref.h"
#include "conjure/assets/asset_types.h"
#include "conjure/core/error.h"
#include "conjure/core/executable_path.h"
#include "conjure/core/log.h"
#include "conjure/core/math.h"
#include "conjure/core/result.h"
#include "conjure/core/string_id.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"
#include "conjure/ecs/entity.h"
#include "conjure/ecs/world.h"
#include "conjure/ecs/world_hash.h"
#include "conjure/engine/application.h"
#include "conjure/engine/application_desc.h"
#include "conjure/engine/engine_config.h"
#include "conjure/engine/layer.h"
#include "conjure/engine/project.h"
#include "conjure/engine/ui_event_router.h"
#include "conjure/platform/button_action.h"
#include "conjure/platform/event.h"
#include "conjure/platform/input.h"
#include "conjure/platform/input_state.h"
#include "conjure/platform/key.h"
#include "conjure/platform/mouse_button.h"
#include "conjure/platform/null_backend.h"
#include "conjure/platform/window.h"
#include "conjure/scene/components.h"
#include "conjure/scene/scene.h"
#include "conjure/scene/scene_manager.h"
#include "conjure/text/glyph_pool.h"
#include "conjure/text/text_layout.h"
#include "conjure/ui/contract.h"
#include "conjure/ui/draw_data.h"
#include "conjure/ui/handles.h"
#include "conjure/ui/ui_document.h"
#include "conjure/ui/ui_runtime.h"
#include "conjure/ui/value.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "engine/subsystems/renderer_subsystem.h"

    #include "conjure/core/image.h"
    #include "conjure/renderer/gpu_ids.h"
    #include "conjure/renderer/render_scene.h"
    #include "conjure/renderer/render_target.h"
    #include "conjure/renderer/renderer.h"
    #include "conjure/rhi/texture_format.h"
#endif

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    #include "conjure/scripting/native_api.h"
#endif

#if defined(CONJURE_BUILD_EDITOR) && CONJURE_BUILD_EDITOR
    #include "conjure/engine/imgui_layer.h"

    #include <imgui.h>
#endif

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <format>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

// ui_subsystem (docs/design/19_ui_system.md 4.1, 4.2, 6.2, 13.2, 17.3): a runtime creates the registry's STARTUP
// instances during initialise(), the subsystem routes the game's pointer through the HUD (presses on a button are
// consumed, moves and keys never are), the GAME list goes onto the game's picture (a host's target, the headless
// runtime's off-screen target) and clears it once the UI paints nothing, a hidden surface still gets a layout, a
// steady frame allocates nothing, the UI leaves the world_hash alone, with scripting the event queue hands managed
// RELEASED records for a gone instance, ui.default_font is resident before the first instance (12.8), and a baked
// font's pages are textures from its load to its unload.

using namespace conjure;
using namespace conjure::engine;
using namespace conjure::testing;

namespace {

    // Like test_hierarchy_propagation.cpp, require zero even with MSVC debug iterators.
    // This budget may only go down, never up.
    constexpr u64 EMPTY_FRAME_ALLOCATION_BUDGET = 0;

    // A red screen over the whole surface with a button in its top-left quarter of the 1920 x 1080 reference, which
    // emits Clicked when clicked.
    constexpr std::string_view UI_SUBSYSTEM_HUD = R"({"format": "conjure.ui", "version": 1, "kind": "SCREEN",
      "nextNodeId": 3, "nextMemberId": 2,
      "contract": {"name": "TestHud", "properties": [], "events": [{"id": 1, "name": "Clicked", "payload": []}]},
      "root": {"id": 1, "type": "panel", "name": "Root", "colour": [1, 0, 0, 1], "children": [
        {"id": 2, "type": "button", "name": "Go", "layout": {"pivot": [0, 0],
          "x": {"anchor": 0, "position": 0, "size": {"mode": "FIXED", "value": 960}},
          "y": {"anchor": 0, "position": 0, "size": {"mode": "FIXED", "value": 540}}}}]},
      "bindings": [],
      "routes": [{"node": 2, "on": "clicked", "do": [{"do": "emit", "event": "Clicked"}]}]})";

    // The same screen with its button in the middle, laid out from (480, 270) to (960, 540) and leaning by 45 degrees
    // about its centre: at its top it is 135 units further left, at its bottom 135 further right.
    constexpr std::string_view UI_SUBSYSTEM_SLANTED_HUD = R"({"format": "conjure.ui", "version": 1, "kind": "SCREEN",
      "nextNodeId": 3, "nextMemberId": 2,
      "contract": {"name": "TestSlantedHud", "properties": [], "events": [{"id": 1, "name": "Clicked", "payload": []}]},
      "root": {"id": 1, "type": "panel", "name": "Root", "colour": [1, 0, 0, 1], "children": [
        {"id": 2, "type": "button", "name": "Go", "renderTransform": {"skew": [45, 0]}, "layout": {"pivot": [0.5, 0.5],
          "x": {"anchor": 0, "position": 720, "size": {"mode": "FIXED", "value": 480}},
          "y": {"anchor": 0, "position": 405, "size": {"mode": "FIXED", "value": 270}}}}]},
      "bindings": [],
      "routes": [{"node": 2, "on": "clicked", "do": [{"do": "emit", "event": "Clicked"}]}]})";

    // The same screen with a score label bound to its INT member Score (member index 0), in the engine's font.
    constexpr std::string_view UI_SUBSYSTEM_SCORE_HUD = R"({"format": "conjure.ui", "version": 1, "kind": "SCREEN",
      "nextNodeId": 4, "nextMemberId": 3,
      "contract": {"name": "TestScoreHud",
        "properties": [{"id": 2, "name": "Score", "kind": "INT", "direction": "in", "default": 0}],
        "events": [{"id": 1, "name": "Clicked", "payload": []}]},
      "root": {"id": 1, "type": "panel", "name": "Root", "colour": [1, 0, 0, 1], "children": [
        {"id": 2, "type": "button", "name": "Go", "layout": {"pivot": [0, 0],
          "x": {"anchor": 0, "position": 0, "size": {"mode": "FIXED", "value": 960}},
          "y": {"anchor": 0, "position": 0, "size": {"mode": "FIXED", "value": 540}}}},
        {"id": 3, "type": "label", "name": "Points", "text": "Score", "size": 120, "layout": {"pivot": [0, 0],
          "x": {"anchor": 0, "position": 0, "size": {"mode": "FIT"}}, "y": {"anchor": 0, "position": 600}}}]},
      "bindings": [{"node": 3, "prop": "text", "source": "Score", "convert": [{"fmt": "Score {0, number}"}]}],
      "routes": [{"node": 2, "on": "clicked", "do": [{"do": "emit", "event": "Clicked"}]}]})";

    constexpr std::string_view UI_SUBSYSTEM_SCORE_SETTINGS = R"("ui": {"registry": "assets://ui/game.uiregistry.json",
      "default_font": "engine://fonts/inter/inter.font.json"})";

    constexpr std::string_view UI_SUBSYSTEM_REGISTRY = R"({"format": "conjure.ui_registry", "version": 1,
      "instances": [{"name": "Hud", "asset": "assets://ui/hud.ui.json", "create": "STARTUP"}]})";

    constexpr std::string_view UI_SUBSYSTEM_REGISTRY_PATH = "assets://ui/game.uiregistry.json";
    constexpr std::string_view UI_SUBSYSTEM_SETTINGS = R"("ui": {"registry": "assets://ui/game.uiregistry.json"})";

    void ui_subsystem_write(const std::filesystem::path &file, std::string_view text) {
        std::filesystem::create_directories(file.parent_path());
        std::ofstream stream(file, std::ios::binary | std::ios::trunc);
        REQUIRE(stream.is_open());
        stream << text;
    }

    /// <summary>
    /// A project in 'directory' holding the HUD ('hud', by default UI_SUBSYSTEM_HUD) and a registry that starts it,
    /// with 'settings' as its project.json "ui" member (by default naming that registry), as an application descriptor
    /// over 'config'.
    /// </summary>
    [[nodiscard]] application_desc ui_subsystem_project(
      const temp_directory &directory,
      engine_config config,
      std::string_view settings = UI_SUBSYSTEM_SETTINGS,
      std::string_view registry = UI_SUBSYSTEM_REGISTRY,
      std::string_view hud = UI_SUBSYSTEM_HUD
    ) {
        ui_subsystem_write(directory.path() / "assets" / "ui" / "hud.ui.json", hud);
        ui_subsystem_write(directory.path() / "assets" / "ui" / "game.uiregistry.json", registry);
        project loaded = engine_test::write_project(directory.path(), "ui_game", {}, settings);
        config.projectPath = loaded.root_directory();
        loaded.apply_to(config);
        application_desc desc = engine_test::make_desc(config);
        desc.project = std::move(loaded);
        return desc;
    }

    [[nodiscard]] ui_subsystem &ui_subsystem_of(application &app) {
        return CONJURE_REQUIRE_NOT_NULL(ui_subsystem::find(app.subsystems()));
    }

    [[nodiscard]] ui::instance_handle ui_subsystem_hud(application &app) {
        ui::ui_runtime &runtime = CONJURE_REQUIRE_NOT_NULL(app.context().ui);
        return runtime.find_registered(ui::GAME_CONTEXT, "Hud");
    }

    [[nodiscard]] const ui_project_settings &ui_subsystem_settings(application &app) {
        return CONJURE_REQUIRE_NOT_NULL(app.context().project).description().ui;
    }

    /// <summary>
    /// Shows the HUD and runs the frame whose step 3 presents and lays it out.
    /// </summary>
    void ui_subsystem_show_hud(application &app) {
        const ui::instance_handle hud = ui_subsystem_hud(app);
        REQUIRE(hud.is_valid());
        CONJURE_REQUIRE_OK(app.context().ui->show_screen(hud));
        CONJURE_REQUIRE_OK(app.step_frame());
    }

    [[nodiscard]] platform::null_backend &ui_subsystem_window(application &app) {
        platform::window &window = CONJURE_REQUIRE_NOT_NULL(app.context().window);
        return CONJURE_REQUIRE_NOT_NULL(window.as_null());
    }

    [[nodiscard]] math::vec2 ui_subsystem_size(const platform::null_backend &window) {
        return math::vec2(static_cast<f32>(window.window_size().x), static_cast<f32>(window.window_size().y));
    }

    [[nodiscard]] platform::event ui_subsystem_button(platform::button_action action) {
        platform::mouse_button_event event = {};
        event.button = platform::mouse_button::LEFT;
        event.action = action;
        return platform::event(event);
    }

    [[nodiscard]] platform::event ui_subsystem_key(platform::key code) {
        platform::key_event event = {};
        event.keyCode = code;
        event.action = platform::button_action::PRESS;
        return platform::event(event);
    }

    [[nodiscard]] platform::event ui_subsystem_move(f32 x, f32 y) {
        return platform::event(platform::mouse_move_event{.position = math::vec2(x, y)});
    }

    /// <summary>
    /// The world_hash after each of five fixed-delta frames of a runtime holding three placed entities; with 'withUi'
    /// the HUD is shown, clicked and destroyed in between.
    /// </summary>
    [[nodiscard]] std::vector<u64> ui_subsystem_hashes(bool withUi) {
        temp_directory directory(withUi ? "engine_ui_subsystem_hash_ui" : "engine_ui_subsystem_hash_plain");
        application app(ui_subsystem_project(directory, engine_test::inline_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        scene::scene &active = CONJURE_REQUIRE_NOT_NULL(app.context().scenes).active();
        for (u32 index = 0; index < 3; ++index) {
            const core::result<ecs::entity> placed = active.create_entity(core::string_id("placed"));
            CONJURE_REQUIRE_OK(placed);
            // Scene entities get a random guid, which the hash covers.
            CONJURE_REQUIRE_OK(active.set_guid(placed.value(), core::uuid(0x0a11ull, index + 1)));
            scene::local_transform place = {};
            place.position = math::vec3(static_cast<f32>(index), 1.0f, 0.0f);
            CONJURE_REQUIRE_OK(active.set_local_transform(placed.value(), place));
        }
        ui::ui_runtime &runtime = CONJURE_REQUIRE_NOT_NULL(app.context().ui);
        platform::null_backend &window = ui_subsystem_window(app);
        const math::vec2 size = ui_subsystem_size(window);
        const u64 queuedBefore = runtime.counters().occurrencesQueued;
        std::vector<u64> hashes = {};
        const auto step = [&app, &hashes]() {
            CONJURE_REQUIRE_OK(app.step_frame(1.0 / 60.0));
            hashes.push_back(ecs::world_hash(CONJURE_REQUIRE_NOT_NULL(app.context().world)));
        };

        step();
        if (withUi) {
            CONJURE_REQUIRE_OK(runtime.show_screen(ui_subsystem_hud(app)));
        }
        step();
        if (withUi) {
            window.push_event(ui_subsystem_move(size.x * 0.2f, size.y * 0.2f));
            window.push_event(ui_subsystem_button(platform::button_action::PRESS));
            window.push_event(ui_subsystem_button(platform::button_action::RELEASE));
        }
        step();
        step();
        if (withUi) {
            CHECK(runtime.counters().occurrencesQueued > queuedBefore);
            app.stop_game_ui();
        }
        step();
        app.shutdown();
        return hashes;
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    // A label "Score 120" of 480 units, in the project's default font and nothing else.
    constexpr std::string_view UI_SUBSYSTEM_BAKED_HUD = R"({"format": "conjure.ui", "version": 1, "kind": "SCREEN",
      "nextNodeId": 3, "nextMemberId": 1, "contract": {"name": "BakedHud", "properties": [], "events": []},
      "root": {"id": 1, "type": "panel", "name": "Root", "colour": [0, 0, 0, 0], "children": [
        {"id": 2, "type": "label", "name": "Points", "text": "Score 120", "size": 480, "layout": {"pivot": [0, 0],
          "x": {"anchor": 0, "position": 0, "size": {"mode": "FIT"}}, "y": {"anchor": 0, "position": 0}}}]},
      "bindings": [], "routes": []})";

    constexpr std::string_view UI_SUBSYSTEM_BAKED_FONT = "assets://fonts/baked.font.json";
    constexpr std::string_view UI_SUBSYSTEM_BAKED_SETTINGS = R"("ui": {"registry": "assets://ui/game.uiregistry.json",
      "default_font": "assets://fonts/baked.font.json"})";
    constexpr std::string_view UI_SUBSYSTEM_SDF = R"("mode": "SDF", "sdf": {"bakeEmPx": 32, "spreadPx": 6})";
    constexpr std::string_view UI_SUBSYSTEM_RASTER = R"("mode": "RASTER", "raster": {"sizes": [32], "scales": [1]})";
    constexpr std::string_view UI_SUBSYSTEM_PIXELS =
      R"("mode": "RASTER", "raster": {"sizes": [32], "scales": [1], "antialias": false})";

    /// <summary>
    /// Writes a copy of the engine font as the project's font "baked", baked with these members of "render".
    /// </summary>
    void ui_subsystem_write_baked_font(const temp_directory &directory, std::string_view render) {
        const std::filesystem::path fonts = directory.path() / "assets" / "fonts";
        ui_subsystem_write(
          fonts / "baked.font.json",
          std::format(
            R"({{"format": "conjure.font", "version": 1, "faces": {{"regular": "baked.ttf"}},
              "render": {{{}}}, "glyphs": {{"sets": ["BASIC_LATIN"]}}}})",
            render
          )
        );
        std::error_code copyError = {};
        std::filesystem::copy_file(
          core::executable_directory() / "engine" / "fonts" / "inter" / "Inter-Regular.ttf",
          fonts / "baked.ttf",
          std::filesystem::copy_options::overwrite_existing,
          copyError
        );
        REQUIRE_FALSE(copyError);
    }

    /// <summary>
    /// An editor on the null device, with a 64 x 64 display-referred target standing in for its Game panel's picture.
    /// </summary>
    struct ui_subsystem_editor {
        temp_directory directory{"engine_ui_subsystem_editor"};
        application app;
        renderer::render_target_id picture = {};
        f32 pictureSize = 64.0f;

        ui_subsystem_editor() :
            ui_subsystem_editor(UI_SUBSYSTEM_SETTINGS, 64) {
        }

        /// <summary>
        /// An editor whose project.json "ui" member is 'settings', its picture 'size' pixels square, with 'overlay'
        /// (when given) attached at initialise over the game's layers, as the editor's ImGui layer is, and 'hud' as
        /// the document the registry starts; with 'render' the project has the font "baked" with those members.
        /// </summary>
        ui_subsystem_editor(
          std::string_view settings,
          u32 size,
          std::unique_ptr<layer> overlay = nullptr,
          std::string_view hud = UI_SUBSYSTEM_HUD,
          std::string_view render = {}
        ) :
            app(editor_project(directory, settings, hud, render)),
            pictureSize(static_cast<f32>(size)) {
            if (overlay != nullptr) {
                REQUIRE(app.layers().push_overlay(std::move(overlay)) != nullptr);
            }
            CONJURE_REQUIRE_OK(app.initialise());
            renderer::render_target_desc desc = {};
            desc.size = math::uvec2(size, size);
            desc.colourFormat = rhi::texture_format::RGBA8_UNORM;
            desc.withDepth = false;
            renderer::renderer &drawing = CONJURE_REQUIRE_NOT_NULL(app.context().renderer);
            core::result<renderer::render_target_id> created = drawing.create_render_target(desc);
            CONJURE_REQUIRE_OK(created);
            picture = created.value();
        }

        ~ui_subsystem_editor() {
            app.shutdown();
        }

        ui_subsystem_editor(const ui_subsystem_editor &) = delete;
        ui_subsystem_editor &operator=(const ui_subsystem_editor &) = delete;

        [[nodiscard]] static engine_config editor_config() {
            engine_config config = engine_test::inline_config();
            engine_test::enable_null_rendering(config);
            config.editor = true;
            return config;
        }

        [[nodiscard]] static application_desc editor_project(
          const temp_directory &directory,
          std::string_view settings,
          std::string_view hud,
          std::string_view render
        ) {
            if (!render.empty()) {
                ui_subsystem_write_baked_font(directory, render);
            }
            return ui_subsystem_project(directory, editor_config(), settings, UI_SUBSYSTEM_REGISTRY, hud);
        }

        /// <summary>
        /// The Game panel shows the picture in the window rectangle (100, 50) to (164, 114).
        /// </summary>
        void show_picture() {
            game_ui_surface surface = make_game_ui_surface(
              math::rect{math::vec2(100.0f, 50.0f), math::vec2(164.0f, 114.0f)}, math::vec2(pictureSize)
            );
            surface.pictureTarget = picture.to_u64();
            app.set_game_ui_surface(surface);
        }

        [[nodiscard]] const renderer::render_stats &stats() {
            return CONJURE_REQUIRE_NOT_NULL(app.context().renderer).stats();
        }
    };
#endif

    // A screen holding one label with no font of its own, started by the registry as "Hud".
    constexpr std::string_view UI_SUBSYSTEM_LABEL = R"({"format": "conjure.ui", "version": 1, "kind": "SCREEN",
      "nextNodeId": 3, "nextMemberId": 1, "contract": {"name": "LabelHud", "properties": [], "events": []},
      "root": {"id": 1, "type": "panel", "name": "Root", "colour": [0, 0, 0, 0], "children": [
        {"id": 2, "type": "label", "name": "Score", "text": "Score 120", "size": 24}]},
      "bindings": [], "routes": []})";

    constexpr std::string_view UI_SUBSYSTEM_LABEL_REGISTRY = R"({"format": "conjure.ui_registry", "version": 1,
      "instances": [{"name": "Hud", "asset": "assets://ui/label.ui.json", "create": "STARTUP"}]})";

    constexpr std::string_view UI_SUBSYSTEM_INTER = "engine://fonts/inter/inter.font.json";

    /// <summary>
    /// A runtime of the label screen whose project.json names 'defaultFont' as ui.default_font.
    /// </summary>
    [[nodiscard]] application_desc ui_subsystem_label_project(
      const temp_directory &directory,
      std::string_view defaultFont
    ) {
        ui_subsystem_write(directory.path() / "assets" / "ui" / "label.ui.json", UI_SUBSYSTEM_LABEL);
        const std::string settings = std::format(
          R"("ui": {{"registry": "{}", "default_font": "{}"}})",
          UI_SUBSYSTEM_REGISTRY_PATH,
          defaultFont
        );
        return ui_subsystem_project(directory, engine_test::inline_config(), settings, UI_SUBSYSTEM_LABEL_REGISTRY);
    }

    /// <summary>
    /// An editor of a project whose default font is a RASTER one baked with the Latin letters only, and whose label
    /// has a Cyrillic letter too.
    /// </summary>
    [[nodiscard]] application_desc ui_subsystem_two_script_project(const temp_directory &directory) {
        ui_subsystem_write(
          directory.path() / "assets" / "fonts" / "pixel.font.json",
          R"({"format": "conjure.font", "version": 1, "faces": {"regular": "pixel.ttf"},
            "render": {"mode": "RASTER", "raster": {"sizes": [24], "scales": [1]}},
            "glyphs": {"sets": ["BASIC_LATIN"]}})"
        );
        std::error_code copyError = {};
        std::filesystem::copy_file(
          core::executable_directory() / "engine" / "fonts" / "inter" / "Inter-Regular.ttf",
          directory.path() / "assets" / "fonts" / "pixel.ttf",
          copyError
        );
        REQUIRE_FALSE(copyError);
        ui_subsystem_write(
          directory.path() / "assets" / "ui" / "label.ui.json",
          R"({"format": "conjure.ui", "version": 1, "kind": "SCREEN",
            "nextNodeId": 3, "nextMemberId": 1, "contract": {"name": "LabelHud", "properties": [], "events": []},
            "root": {"id": 1, "type": "panel", "name": "Root", "colour": [0, 0, 0, 0], "children": [
              {"id": 2, "type": "label", "name": "Player", "text": "Name \u0416", "size": 24, "layout": {
                "pivot": [0, 0], "x": {"anchor": 0, "position": 0, "size": {"mode": "FIT"}},
                "y": {"anchor": 0, "position": 0}}}]},
            "bindings": [], "routes": []})"
        );
        engine_config config = engine_test::inline_config();
        config.editor = true;
        const std::string uiMember = std::format(
          R"("ui": {{"registry": "{}", "default_font": "assets://fonts/pixel.font.json"}})",
          UI_SUBSYSTEM_REGISTRY_PATH
        );
        return ui_subsystem_project(directory, config, uiMember, UI_SUBSYSTEM_LABEL_REGISTRY);
    }

    /// <summary>
    /// How many draw commands of the GAME context take their glyphs from 'source'.
    /// </summary>
    [[nodiscard]] usize ui_subsystem_text_commands(application &app, ui::glyph_page_ref::source source) {
        const ui::draw_data &drawn =
          CONJURE_REQUIRE_NOT_NULL(CONJURE_REQUIRE_NOT_NULL(app.context().ui).draw_data_of(ui::GAME_CONTEXT));
        return static_cast<usize>(std::ranges::count_if(drawn.commands, [source](const ui::draw_command &command) {
            return command.material == ui::draw_material::COVERAGE_TEXT && command.glyphs.from == source;
        }));
    }

    [[nodiscard]] usize ui_subsystem_errors_naming(const log_capture &logs, std::string_view text) {
        const std::vector<std::string> errors = logs.messages(core::log_level::ERR);
        return static_cast<usize>(std::ranges::count_if(errors, [text](const std::string &error) {
            return error.find(text) != std::string::npos;
        }));
    }
}

TEST_SUITE("engine/ui_subsystem") {

    TEST_CASE("ui_subsystem - the project's default text budgets are the glyph pool's") {
        const ui_text_settings pool = {text::DEFAULT_GLYPH_POOL_PAGES, text::DEFAULT_RASTERISE_PER_FRAME};
        CHECK(ui_text_settings{} == pool);
    }

    TEST_CASE("ui_subsystem - without ui.registry the runtime exists but routes, creates and draws nothing") {
        application app(engine_test::make_desc(engine_test::inline_config()));
        CHECK(app.context().ui == nullptr);
        CONJURE_REQUIRE_OK(app.initialise());
        REQUIRE(app.context().ui != nullptr);
        CHECK(app.current_ui_event_router() == nullptr);
        CHECK_FALSE(app.context().ui->active_screen(ui::GAME_CONTEXT).is_valid());
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK_FALSE(app.game_ui_has_list());
        app.shutdown();
        CHECK(app.context().ui == nullptr);
    }

    TEST_CASE("ui_subsystem - Play presents the chosen screen before scripts and a script can replace it") {
        temp_directory directory("engine_ui_play_screen");
        constexpr std::string_view registry = R"({"format":"conjure.ui_registry","version":1,"startScreen":"Menu",
          "instances":[{"name":"Hud","asset":"assets://ui/hud.ui.json"},
                       {"name":"Menu","asset":"assets://ui/hud.ui.json"}]})";
        auto config = engine_test::inline_config();
        config.editor = true;
        application app(ui_subsystem_project(directory, config, UI_SUBSYSTEM_SETTINGS, registry));
        CONJURE_REQUIRE_OK(app.initialise());
        ui::ui_runtime &runtime = CONJURE_REQUIRE_NOT_NULL(app.context().ui);
        CHECK_FALSE(runtime.active_screen(ui::GAME_CONTEXT).is_valid());
        CONJURE_REQUIRE_OK(app.start_game_ui(ui_subsystem_settings(app)));
        const auto menu = runtime.find_registered(ui::GAME_CONTEXT, "Menu");
        REQUIRE(menu.is_valid());
        CHECK(runtime.active_screen(ui::GAME_CONTEXT) == menu);
        CHECK_FALSE(runtime.top_modal(ui::GAME_CONTEXT).is_valid());
        CONJURE_REQUIRE_OK(runtime.show_screen(ui_subsystem_hud(app)));
        runtime.publish(1);
        CHECK(runtime.active_screen(ui::GAME_CONTEXT) == ui_subsystem_hud(app));
        CONJURE_REQUIRE_OK(app.start_game_ui(ui_subsystem_settings(app)));
        CHECK(runtime.active_screen(ui::GAME_CONTEXT) == ui_subsystem_hud(app));
        app.stop_game_ui();
        CONJURE_REQUIRE_OK(app.start_game_ui(ui_subsystem_settings(app)));
        REQUIRE(runtime.active_screen(ui::GAME_CONTEXT).is_valid());
        CHECK(runtime.active_screen(ui::GAME_CONTEXT) == runtime.find_registered(ui::GAME_CONTEXT, "Menu"));
        app.shutdown();
    }

    TEST_CASE("ui_subsystem - a stale start name warns once with its file and leaves registered screens hidden") {
        log_capture logs = {};
        temp_directory directory("engine_ui_missing_start");
        constexpr std::string_view registry = R"({"format":"conjure.ui_registry","version":1,"startScreen":"Gone",
          "instances":[{"name":"Hud","asset":"assets://ui/hud.ui.json"}]})";
        application app(ui_subsystem_project(directory, engine_test::inline_config(), UI_SUBSYSTEM_SETTINGS, registry));
        CONJURE_REQUIRE_OK(app.initialise());
        CONJURE_REQUIRE_OK(app.start_game_ui(ui_subsystem_settings(app)));
        CHECK(ui_subsystem_hud(app).is_valid());
        CHECK_FALSE(app.context().ui->active_screen(ui::GAME_CONTEXT).is_valid());
        const auto warnings = logs.messages(core::log_level::WARN);
        CHECK(std::ranges::count_if(warnings, [](const std::string &message) {
                  return message.find("Gone") != std::string::npos &&
                    message.find(UI_SUBSYSTEM_REGISTRY_PATH) != std::string::npos;
              }) == 1);
        app.shutdown();
    }

    TEST_CASE("ui_subsystem - a runtime creates the registry's STARTUP instances during initialise, hidden") {
        log_capture logs = {};
        temp_directory directory("engine_ui_subsystem_startup");
        application app(ui_subsystem_project(directory, engine_test::inline_config()));
        CONJURE_REQUIRE_OK(app.initialise());

        // Before the first frame, so before scripting's first flush: every OnCreate finds the instance.
        const ui::instance_handle hud = ui_subsystem_hud(app);
        CHECK(hud.is_valid());
        CHECK(app.context().ui->is_alive(hud));
        CHECK_FALSE(app.context().ui->active_screen(ui::GAME_CONTEXT).is_valid());
        CHECK(app.current_ui_event_router() == &ui_subsystem_of(app));

        // Started already: starting again creates nothing more; stopping destroys them.
        CONJURE_REQUIRE_OK(app.start_game_ui(ui_subsystem_settings(app)));
        CHECK(ui_subsystem_hud(app) == hud);
        app.stop_game_ui();
        CHECK_FALSE(app.context().ui->is_alive(hud));
        CHECK_FALSE(ui_subsystem_hud(app).is_valid());
        CHECK(logs.count(core::log_level::ERR) == 0);
        app.shutdown();
        CHECK(app.current_ui_event_router() == nullptr);
    }

    TEST_CASE("ui_subsystem - a press on a HUD button is consumed, but moves and keys always reach the input state") {
        temp_directory directory("engine_ui_subsystem_routing");
        application app(ui_subsystem_project(directory, engine_test::inline_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        ui_subsystem_show_hud(app);
        platform::null_backend &window = ui_subsystem_window(app);
        const platform::input &input = CONJURE_REQUIRE_NOT_NULL(app.context().input);
        // The null window's framebuffer is its logical size: a window position is a surface pixel.
        REQUIRE(window.framebuffer_size() == window.window_size());
        const math::vec2 size = ui_subsystem_size(window);

        // Over the button (the top-left quarter of the reference, so of any surface under MATCH_MIN at 16:9).
        window.push_event(ui_subsystem_move(size.x * 0.2f, size.y * 0.2f));
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(app.ui_capture() == ui_capture_flags::POINTER);
        CHECK(input.snapshot().mousePosition == math::vec2(size.x * 0.2f, size.y * 0.2f));

        // The cursor stays continuous over the button; the press is the button's, W and Space are the game's.
        window.push_event(ui_subsystem_move(size.x * 0.25f, size.y * 0.2f));
        window.push_event(ui_subsystem_button(platform::button_action::PRESS));
        window.push_event(ui_subsystem_key(platform::key::W));
        window.push_event(ui_subsystem_key(platform::key::SPACE));
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(input.snapshot().mousePosition == math::vec2(size.x * 0.25f, size.y * 0.2f));
        CHECK(input.snapshot().mouseDelta == math::vec2(size.x * 0.05f, 0.0f));
        CHECK_FALSE(input.snapshot().is_mouse_button_down(platform::mouse_button::LEFT));
        CHECK(input.snapshot().is_key_pressed(platform::key::W));
        CHECK(input.snapshot().is_key_pressed(platform::key::SPACE));
        CHECK(app.ui_capture() == ui_capture_flags::POINTER);

        window.push_event(ui_subsystem_button(platform::button_action::RELEASE));
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK_FALSE(input.snapshot().is_mouse_button_down(platform::mouse_button::LEFT));

        // Off the button, over the red panel: no capture, and a press reaches the game.
        window.push_event(ui_subsystem_move(size.x * 0.9f, size.y * 0.9f));
        window.push_event(ui_subsystem_button(platform::button_action::PRESS));
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(app.ui_capture() == ui_capture_flags::NONE);
        CHECK(input.snapshot().is_mouse_button_pressed(platform::mouse_button::LEFT));
        app.shutdown();
    }

    TEST_CASE("ui_subsystem - a locked cursor sends a press over the HUD to the game alone") {
        temp_directory directory("engine_ui_subsystem_locked");
        application app(ui_subsystem_project(directory, engine_test::inline_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        ui_subsystem_show_hud(app);
        auto &window = ui_subsystem_window(app);
        const auto size = ui_subsystem_size(window);
        const auto &runtime = CONJURE_REQUIRE_NOT_NULL(app.context().ui);
        const auto &input = CONJURE_REQUIRE_NOT_NULL(app.context().input);
        CONJURE_REQUIRE_OK(window.set_cursor_mode(platform::cursor_mode::DISABLED));
        CONJURE_REQUIRE_OK(app.step_frame());
        const u64 before = runtime.counters().occurrencesQueued;
        window.push_event(ui_subsystem_move(size.x * 0.2f, size.y * 0.2f));
        window.push_event(ui_subsystem_button(platform::button_action::PRESS));
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(input.snapshot().is_mouse_button_pressed(platform::mouse_button::LEFT));
        CHECK(app.ui_capture() == ui_capture_flags::NONE);
        window.push_event(ui_subsystem_button(platform::button_action::RELEASE));
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(runtime.counters().occurrencesQueued == before);
        app.shutdown();
    }

    TEST_CASE("ui_subsystem - in a framed picture the HUD lies in the picture and takes the pointer there") {
        temp_directory directory("engine_ui_subsystem_framed");
        engine_config config = engine_test::inline_config();
        application app(ui_subsystem_project(
          directory, config, std::string(UI_SUBSYSTEM_SETTINGS) + R"(, "window": {"aspect_ratio": "9:16"})"
        ));
        CONJURE_REQUIRE_OK(app.initialise());
        platform::null_backend &window = ui_subsystem_window(app);
        REQUIRE(window.framebuffer_size() == math::uvec2(1280, 720));
        ui_subsystem_show_hud(app);
        const platform::input &input = CONJURE_REQUIRE_NOT_NULL(app.context().input);
        CHECK(app.current_game_screen().place() == math::urect{437, 0, 405, 720});

        // The button starts at the picture's corner, 437 pixels into the window.
        window.push_event(ui_subsystem_move(440.0f, 20.0f));
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(app.ui_capture() == ui_capture_flags::POINTER);
        window.push_event(ui_subsystem_move(430.0f, 20.0f));
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(app.ui_capture() == ui_capture_flags::NONE);

        // A press on the button let go over the bar is no click; let go over the button it is one.
        ui::ui_runtime &runtime = CONJURE_REQUIRE_NOT_NULL(app.context().ui);
        const auto click = [&](f32 releasedAt) {
            const u64 before = runtime.counters().occurrencesQueued;
            window.push_event(ui_subsystem_move(440.0f, 20.0f));
            window.push_event(ui_subsystem_button(platform::button_action::PRESS));
            CONJURE_REQUIRE_OK(app.step_frame());
            CHECK_FALSE(input.snapshot().is_mouse_button_down(platform::mouse_button::LEFT));
            window.push_event(ui_subsystem_move(releasedAt, 20.0f));
            window.push_event(ui_subsystem_button(platform::button_action::RELEASE));
            CONJURE_REQUIRE_OK(app.step_frame());
            return runtime.counters().occurrencesQueued - before;
        };
        CHECK(click(430.0f) == 0);
        CHECK(click(445.0f) == 1);
        app.shutdown();
    }

    TEST_CASE("ui_subsystem - a click inside a slanted HUD button clicks it, one beside its slant is the game's") {
        temp_directory directory("engine_ui_subsystem_slanted");
        application app(ui_subsystem_project(
          directory,
          engine_test::inline_config(),
          UI_SUBSYSTEM_SETTINGS,
          UI_SUBSYSTEM_REGISTRY,
          UI_SUBSYSTEM_SLANTED_HUD
        ));
        CONJURE_REQUIRE_OK(app.initialise());
        ui_subsystem_show_hud(app);
        platform::null_backend &window = ui_subsystem_window(app);
        const platform::input &input = CONJURE_REQUIRE_NOT_NULL(app.context().input);
        const ui::ui_runtime &runtime = CONJURE_REQUIRE_NOT_NULL(app.context().ui);
        const math::vec2 size = ui_subsystem_size(window);
        // Whether a click at a place of the 1920 x 1080 reference reaches the button; the game then sees no press.
        const auto clicks = [&](f32 x, f32 y) {
            const u64 before = runtime.counters().occurrencesQueued;
            window.push_event(ui_subsystem_move(size.x * x / 1920.0f, size.y * y / 1080.0f));
            window.push_event(ui_subsystem_button(platform::button_action::PRESS));
            CONJURE_REQUIRE_OK(app.step_frame());
            const bool game = input.snapshot().is_mouse_button_pressed(platform::mouse_button::LEFT);
            window.push_event(ui_subsystem_button(platform::button_action::RELEASE));
            CONJURE_REQUIRE_OK(app.step_frame());
            const bool clicked = runtime.counters().occurrencesQueued > before;
            CHECK(game != clicked);
            return clicked;
        };
        CHECK(clicks(720.0f, 405.0f));
        CHECK(clicks(400.0f, 290.0f));              // left of the rectangle it was laid out in
        CHECK(clicks(1040.0f, 520.0f));
        CHECK_FALSE(clicks(900.0f, 290.0f));        // inside that rectangle, beside the slant
        CHECK_FALSE(clicks(540.0f, 520.0f));
        app.shutdown();
    }

    TEST_CASE("ui_subsystem - a pointer move maps from window units to the picture's pixels") {
        temp_directory directory("engine_ui_subsystem_scale");
        application app(ui_subsystem_project(directory, engine_test::inline_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        platform::null_backend &window = ui_subsystem_window(app);
        window.simulate_content_scale(math::vec2(2.0f, 2.0f));
        ui_subsystem_show_hud(app);
        const math::uvec2 units = window.window_size();
        REQUIRE(window.framebuffer_size() == math::uvec2(units.x * 2, units.y * 2));
        const math::vec2 size = ui_subsystem_size(window);

        // The button spans the left half of the picture's width, so of the window's: 0.45 is over it, 0.55 past it.
        window.push_event(ui_subsystem_move(size.x * 0.45f, size.y * 0.2f));
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(app.ui_capture() == ui_capture_flags::POINTER);
        window.push_event(ui_subsystem_move(size.x * 0.55f, size.y * 0.2f));
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(app.ui_capture() == ui_capture_flags::NONE);
        app.shutdown();
    }

    TEST_CASE("ui_subsystem - the monitor's OS scale is the UI's content scale from the next frame on") {
        temp_directory directory("engine_ui_subsystem_os_scale");
        application app(ui_subsystem_project(directory, engine_test::inline_config()));
        CONJURE_REQUIRE_OK(app.initialise());
        ui_subsystem_show_hud(app);
        const ui::ui_context &game = app.context().ui->game_context();
        CHECK(game.desc().contentScale == 1.0f);
        ui_subsystem_window(app).simulate_monitor_scale(math::vec2(1.5f, 1.5f));
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(game.desc().contentScale == 1.5f);
        app.shutdown();
    }

    TEST_CASE("ui_subsystem - the project's scale policy and reference size are the game UI's, from each Play on") {
        {
            temp_directory directory("engine_ui_subsystem_scaling");
            application app(ui_subsystem_project(
              directory,
              engine_test::inline_config(),
              R"("ui": {"registry": "assets://ui/game.uiregistry.json", "scale_policy": "match_height",
                "reference_size": [1280, 540]})"
            ));
            CONJURE_REQUIRE_OK(app.initialise());
            ui_subsystem_show_hud(app);
            const ui::ui_context &game = app.context().ui->game_context();
            CHECK(game.desc().scalePolicy == ui::scale_policy::MATCH_HEIGHT);
            CHECK(game.desc().referenceSize == math::vec2(1280.0f, 540.0f));
            CHECK(game.scale() == ui_subsystem_size(ui_subsystem_window(app)).y / 540.0f);
            app.shutdown();
        }
        // Play hands over the settings the editor has by then; a game that runs keeps those it started with.
        ui_subsystem_editor editor = {};
        application &app = editor.app;
        editor.show_picture();
        ui_project_settings settings = ui_subsystem_settings(app);
        CONJURE_REQUIRE_OK(app.start_game_ui(settings));
        const ui::ui_context &game = app.context().ui->game_context();
        CHECK(game.desc().scalePolicy == ui::scale_policy::MATCH_MIN);
        CHECK(game.desc().referenceSize == math::vec2(1920.0f, 1080.0f));
        settings.scalePolicy = ui::scale_policy::PHYSICAL;
        settings.referenceSize = math::vec2(640.0f, 360.0f);
        CONJURE_REQUIRE_OK(app.start_game_ui(settings));
        CHECK(game.desc().scalePolicy == ui::scale_policy::MATCH_MIN);
        app.stop_game_ui();
        CONJURE_REQUIRE_OK(app.start_game_ui(settings));
        CHECK(game.desc().scalePolicy == ui::scale_policy::PHYSICAL);
        CHECK(game.desc().referenceSize == math::vec2(640.0f, 360.0f));
        app.stop_game_ui();
    }

    TEST_CASE("ui_subsystem - a runtime whose ui.registry names no asset fails initialise and keeps no UI") {
        log_capture logs = {};
        logs.allow_errors();
        temp_directory directory("engine_ui_subsystem_no_registry");
        application app(ui_subsystem_project(
          directory, engine_test::inline_config(), R"("ui": {"registry": "assets://ui/missing.uiregistry.json"})"
        ));
        const core::result<void> started = app.initialise();
        REQUIRE_FALSE(started.has_value());
        CHECK(started.get_error().generic_code() == core::error_code::NOT_FOUND);
        CHECK(started.get_error().message().find("ui.registry") != std::string::npos);
        CHECK(started.get_error().message().find("project.cnjr") != std::string::npos);
        CHECK(app.context().ui == nullptr);
        CHECK(app.current_ui_event_router() == nullptr);
        app.shutdown();
        CHECK(app.context().ui == nullptr);
    }

    TEST_CASE("ui_subsystem - a registry document that does not load creates no instance, and the others start") {
        log_capture logs = {};
        logs.allow_errors();
        temp_directory directory("engine_ui_subsystem_broken");
        ui_subsystem_write(directory.path() / "assets" / "ui" / "broken.ui.json", R"({"format": "conjure.ui"})");
        constexpr std::string_view registry = R"({"format": "conjure.ui_registry", "version": 1, "instances": [
          {"name": "Broken", "asset": "assets://ui/broken.ui.json", "create": "STARTUP"},
          {"name": "Hud", "asset": "assets://ui/hud.ui.json", "create": "STARTUP"}]})";
        application app(ui_subsystem_project(directory, engine_test::inline_config(), UI_SUBSYSTEM_SETTINGS, registry));
        CONJURE_REQUIRE_OK(app.initialise());
        CHECK(ui_subsystem_hud(app).is_valid());
        CHECK_FALSE(app.context().ui->find_registered(ui::GAME_CONTEXT, "Broken").is_valid());
        const std::vector<std::string> errors = logs.messages(core::log_level::ERR);
        CHECK(std::ranges::count_if(errors, [](const std::string &text) {
                  return text.find("'Broken' of the UI registry creates no instance") != std::string::npos;
              })
              == 1);
        app.shutdown();
    }

    TEST_CASE("ui_subsystem - game UI activity leaves world_hash unchanged") {
        // The same frames with and without the HUD shown, clicked and destroyed hash the same world, frame by frame.
        const std::vector<u64> plain = ui_subsystem_hashes(false);
        const std::vector<u64> withUi = ui_subsystem_hashes(true);
        REQUIRE(plain.size() == 5);
        CHECK(withUi == plain);
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    TEST_CASE("ui_subsystem - the editor draws the game's UI onto its Game panel's picture, never its back buffer") {
        ui_subsystem_editor editor = {};
        application &app = editor.app;
        // The editor creates the game's instances at Play only.
        CHECK_FALSE(ui_subsystem_hud(app).is_valid());
        CONJURE_REQUIRE_OK(app.start_game_ui(ui_subsystem_settings(app)));
        ui_subsystem_show_hud(app);

        // No Game panel yet (the WINDOW surface): the editor's back buffer is not the game's picture.
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK_FALSE(app.game_ui_has_list());
        CHECK(editor.stats().uiListsDrawn == 0);

        // The panel shows the picture: the list goes onto its target, which no camera renders into.
        editor.show_picture();
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(app.game_ui_has_list());
        CHECK(editor.stats().uiListsDrawn == 1);
        CHECK(editor.stats().uiListsRefused == 0);
        CHECK(editor.stats().uiOnlyViews == 1);

        // Stop: one empty list clears the picture, then no list is extracted.
        app.stop_game_ui();
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK_FALSE(app.game_ui_has_list());
        CHECK(editor.stats().uiOnlyViews == 1);
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(editor.stats().uiOnlyViews == 0);
        CHECK(editor.stats().uiListsDrawn == 0);
    }

    TEST_CASE("ui_subsystem - without a second display a steady HUD allocates nothing and draws just once") {
        ui_subsystem_editor editor = {};
        auto &app = editor.app;
        editor.show_picture();
        auto &drawing = CONJURE_REQUIRE_NOT_NULL(app.context().renderer);
        renderer::render_view plain = {};
        plain.target = editor.picture;
        const auto step = [&]() {
            drawing.submit_view(plain);
            CONJURE_REQUIRE_OK(app.step_frame());
        };
        // Measure the same submitted view without the HUD. A normal camera must not trigger another layout.
        step();
        step();
        u64 plainFrame = 0;
        for (u32 frame = 0; frame < 3; ++frame) {
            allocation_scope scope = {};
            step();
            plainFrame = std::max(plainFrame, scope.allocation_count());
        }
        CONJURE_REQUIRE_OK(app.start_game_ui(ui_subsystem_settings(app)));
        drawing.submit_view(plain);
        ui_subsystem_show_hud(app);
        for (u32 frame = 0; frame < 6; ++frame) {
            step();
        }
        const auto &runtime = CONJURE_REQUIRE_NOT_NULL(app.context().ui);
        const auto before = runtime.counters();
        for (u32 frame = 0; frame < 8; ++frame) {
            allocation_scope scope = {};
            step();
            const u64 allocations = scope.allocation_count();
            CHECK(allocations <= plainFrame);
            CHECK(editor.stats().uiListsDrawn == 1);
            CHECK(editor.stats().uploadsCompleted == 0);
        }
        CHECK(runtime.counters().layoutsRun == before.layoutsRun);
        CHECK(runtime.counters().paintsRun == before.paintsRun);
    }

    TEST_CASE("ui_subsystem - two camera displays take the shown HUD at sync without a Game panel") {
        ui_subsystem_editor editor = {};
        auto &app = editor.app;
        auto &drawing = CONJURE_REQUIRE_NOT_NULL(app.context().renderer);
        renderer::render_target_desc desc = {};
        desc.size = {256, 144};
        desc.colourFormat = rhi::texture_format::RGBA8_UNORM;
        const auto second = drawing.create_render_target(desc);
        CONJURE_REQUIRE_OK(second);
        renderer::render_view small = {};
        small.target = editor.picture;
        small.flags = renderer::view_flags::GAME_UI;
        small.viewport = {0, 14, 64, 36};
        renderer::render_view wide = {};
        wide.target = *second;
        wide.flags = renderer::view_flags::GAME_UI;
        const auto queue = [&]() {
            drawing.submit_view(small);
            drawing.submit_view(wide);
            REQUIRE(drawing.submitted_views().size() == 2);
            CHECK(drawing.submitted_views()[1].target == wide.target);
        };
        CONJURE_REQUIRE_OK(app.start_game_ui(ui_subsystem_settings(app)));
        queue();
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(editor.stats().uiListsDrawn == 0);
        queue();
        ui_subsystem_show_hud(app);
        CHECK(drawing.submitted_views().empty());
        CHECK(editor.stats().uiListsDrawn == 2);
        CHECK(editor.stats().uiListsRefused == 0);
        CHECK(editor.stats().uiOnlyViews == 0);
        CHECK_FALSE(app.game_ui_has_list());

        small.flags = renderer::view_flags::NONE;
        queue();
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(editor.stats().uiListsDrawn == 1);
        // No request this frame. A surviving list would have no matching view and be refused.
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(editor.stats().uiListsDrawn == 0);
        CHECK(editor.stats().uiListsRefused == 0);

        queue();
        app.stop_game_ui();
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(editor.stats().viewsRendered == 2);
        CHECK(editor.stats().uiListsDrawn == 0);
        CONJURE_REQUIRE_OK(app.start_game_ui(ui_subsystem_settings(app)));
        ui_subsystem_show_hud(app);
        queue();
        CONJURE_REQUIRE_OK(app.context().ui->destroy_instance(ui_subsystem_hud(app)));
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(editor.stats().uiListsDrawn == 0);
        drawing.destroy_render_target(*second);
    }

    TEST_CASE("ui_subsystem - a frame releases the textures of the pages the glyph pool no longer has") {
        ui_subsystem_editor editor = {};
        application &app = editor.app;
        CONJURE_REQUIRE_OK(app.start_game_ui(ui_subsystem_settings(app)));
        renderer_subsystem &drawing = CONJURE_REQUIRE_NOT_NULL(renderer_subsystem::find(app.subsystems()));
        const text::glyph_pool &pool = CONJURE_REQUIRE_NOT_NULL(app.context().ui).glyph_pool();
        const std::vector<u8> pixels(usize{text::GLYPH_POOL_PAGE_SIZE} * text::GLYPH_POOL_PAGE_SIZE, u8{0x80});
        const u16 extra = 20;
        REQUIRE(drawing.upload_ui_glyph_page(extra, pixels).is_valid());
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(pool.page_count() <= extra);
        CHECK_FALSE(drawing.ui_glyph_page(extra).is_valid());
    }

    TEST_CASE("ui_subsystem - a hidden surface keeps a layout, routes nothing and draws nothing") {
        ui_subsystem_editor editor = {};
        application &app = editor.app;
        // Edit mode: the Game panel hands over a hidden surface every frame before Play.
        app.set_game_ui_surface(game_ui_surface::hidden());
        CONJURE_REQUIRE_OK(app.step_frame());
        CONJURE_REQUIRE_OK(app.step_frame());
        CONJURE_REQUIRE_OK(app.start_game_ui(ui_subsystem_settings(app)));
        const u64 layoutsBefore = app.context().ui->counters().layoutsRun;
        ui_subsystem_show_hud(app);
        // A layout exists before the first non-empty surface: the context laid out against the whole picture.
        CHECK(app.context().ui->counters().layoutsRun > layoutsBefore);
        platform::null_backend &window = ui_subsystem_window(app);
        window.push_event(ui_subsystem_move(10.0f, 10.0f));
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(app.ui_capture() == ui_capture_flags::NONE);
        CHECK_FALSE(app.game_ui_has_list());
        CHECK(editor.stats().uiListsDrawn == 0);

        // The panel opens: the picture's top-left corner is at window (100, 50), one window unit per pixel.
        editor.show_picture();
        window.push_event(ui_subsystem_move(110.0f, 60.0f));
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(app.game_ui_has_list());
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(app.ui_capture() == ui_capture_flags::POINTER);

        // A second Play while the panel is hidden is a new game: it lays out before its first picture too.
        app.stop_game_ui();
        app.set_game_ui_surface(game_ui_surface::hidden());
        CONJURE_REQUIRE_OK(app.step_frame());
        CONJURE_REQUIRE_OK(app.start_game_ui(ui_subsystem_settings(app)));
        const u64 secondPlayBefore = app.context().ui->counters().layoutsRun;
        ui_subsystem_show_hud(app);
        CHECK(app.context().ui->counters().layoutsRun > secondPlayBefore);
        app.stop_game_ui();
    }

    TEST_CASE("ui_subsystem - the first Play lays out before its first picture after edit frames on the window") {
        ui_subsystem_editor editor = {};
        application &app = editor.app;
        // The editor's first frame runs before its Game panel exists, on the default WINDOW surface.
        CHECK(app.current_game_ui_surface().mode == game_ui_surface_mode::WINDOW);
        CONJURE_REQUIRE_OK(app.step_frame());

        // The panel is docked behind another tab, so it hands over a hidden surface before and during Play.
        app.set_game_ui_surface(game_ui_surface::hidden());
        CONJURE_REQUIRE_OK(app.step_frame());
        CONJURE_REQUIRE_OK(app.start_game_ui(ui_subsystem_settings(app)));
        const u64 layoutsBefore = app.context().ui->counters().layoutsRun;
        ui_subsystem_show_hud(app);
        // The game has had no surface since it started: it lays out against the whole picture.
        CHECK(app.context().ui->counters().layoutsRun > layoutsBefore);
        CHECK(app.ui_capture() == ui_capture_flags::NONE);
        CHECK_FALSE(app.game_ui_has_list());
        app.stop_game_ui();
    }

    TEST_CASE("ui_subsystem - a later Play lays out before its first picture after an edit frame on the picture") {
        ui_subsystem_editor editor = {};
        application &app = editor.app;
        editor.show_picture();
        CONJURE_REQUIRE_OK(app.step_frame());
        CONJURE_REQUIRE_OK(app.start_game_ui(ui_subsystem_settings(app)));
        ui_subsystem_show_hud(app);
        app.stop_game_ui();

        // Back in edit mode the Game panel shows its picture for a frame, then is docked behind another tab.
        CONJURE_REQUIRE_OK(app.step_frame());
        app.set_game_ui_surface(game_ui_surface::hidden());
        CONJURE_REQUIRE_OK(app.step_frame());
        CONJURE_REQUIRE_OK(app.start_game_ui(ui_subsystem_settings(app)));
        const u64 layoutsBefore = app.context().ui->counters().layoutsRun;
        ui_subsystem_show_hud(app);
        // The edit frame's picture came before this Play: the new game lays out against the whole picture.
        CHECK(app.context().ui->counters().layoutsRun > layoutsBefore);
        CHECK(app.ui_capture() == ui_capture_flags::NONE);
        CHECK_FALSE(app.game_ui_has_list());
        app.stop_game_ui();
    }

    TEST_CASE("ui_subsystem - Back is rearmed by releases and disconnects while Game is hidden") {
        constexpr std::string_view screen = R"({"format":"conjure.ui","version":1,"kind":"SCREEN",
          "navigation":"CAPTURE","back":{"emit":"Leave"},"nextNodeId":2,"nextMemberId":2,
          "contract":{"name":"TestHud","events":[{"id":1,"name":"Leave"}]},"root":{"id":1,"type":"panel"}})";
        ui_subsystem_editor editor(UI_SUBSYSTEM_SETTINGS, 64, nullptr, screen);
        application &app = editor.app;
        editor.show_picture();
        CONJURE_REQUIRE_OK(app.start_game_ui(ui_subsystem_settings(app)));
        ui_subsystem_show_hud(app);
        platform::null_backend &window = ui_subsystem_window(app);
        using action = platform::button_action;
        const auto press = platform::gamepad_button_event{0, platform::gamepad_button::B, action::PRESS};
        platform::event down = press;
        platform::event up = platform::gamepad_button_event{0, platform::gamepad_button::B, action::RELEASE};
        SUBCASE("Escape release") {
            down = ui_subsystem_key(platform::key::ESCAPE);
            up = platform::key_event{.keyCode = platform::key::ESCAPE, .action = action::RELEASE};
        }
        SUBCASE("B release") {
            down = press;
        }
        SUBCASE("pad unplugged") {
            up = platform::gamepad_connection_event{.gamepadIndex = 0, .connected = false};
        }
        const auto count = [&app] { return app.context().ui->counters().occurrencesQueued; };
        const u64 before = count();
        window.push_event(down);
        CONJURE_REQUIRE_OK(app.step_frame());
        REQUIRE(count() == before + 1);
        app.set_game_ui_surface(game_ui_surface::hidden());
        window.push_event(up);
        CONJURE_REQUIRE_OK(app.step_frame());
        editor.show_picture();
        window.push_event(down);
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(count() == before + 2);
        app.stop_game_ui();
    }

    TEST_CASE("ui_subsystem - a cursor that leaves while the surface is hidden no longer hovers the button") {
        ui_subsystem_editor editor = {};
        application &app = editor.app;
        editor.show_picture();
        CONJURE_REQUIRE_OK(app.start_game_ui(ui_subsystem_settings(app)));
        ui_subsystem_show_hud(app);
        platform::null_backend &window = ui_subsystem_window(app);
        window.push_event(ui_subsystem_move(110.0f, 60.0f));
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(app.ui_capture() == ui_capture_flags::POINTER);

        app.set_game_ui_surface(game_ui_surface::hidden());
        window.push_event(platform::event(platform::cursor_enter_event{.entered = false}));
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(app.ui_capture() == ui_capture_flags::NONE);

        // The picture comes back with the cursor still outside the window: nothing is hovered until it moves in.
        editor.show_picture();
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(app.ui_capture() == ui_capture_flags::NONE);
        window.push_event(ui_subsystem_move(110.0f, 60.0f));
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(app.ui_capture() == ui_capture_flags::POINTER);
        app.stop_game_ui();
    }

    TEST_CASE("ui_subsystem - a mouse that moved while the surface was hidden is where it rests once it shows") {
        ui_subsystem_editor editor = {};
        application &app = editor.app;
        editor.show_picture();
        CONJURE_REQUIRE_OK(app.start_game_ui(ui_subsystem_settings(app)));
        ui_subsystem_show_hud(app);
        platform::null_backend &window = ui_subsystem_window(app);
        const platform::input &input = CONJURE_REQUIRE_NOT_NULL(app.context().input);
        window.push_event(ui_subsystem_move(160.0f, 110.0f));       // off the button
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(app.ui_capture() == ui_capture_flags::NONE);

        app.set_game_ui_surface(game_ui_surface::hidden());
        window.push_event(ui_subsystem_move(110.0f, 60.0f));        // where the button will be
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(app.ui_capture() == ui_capture_flags::NONE);
        editor.show_picture();
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(app.ui_capture() == ui_capture_flags::POINTER);
        window.push_event(ui_subsystem_button(platform::button_action::PRESS));
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK_FALSE(input.snapshot().is_mouse_button_down(platform::mouse_button::LEFT));
        window.push_event(ui_subsystem_button(platform::button_action::RELEASE));
        CONJURE_REQUIRE_OK(app.step_frame());

        // A cursor that then left the window rests nowhere.
        app.set_game_ui_surface(game_ui_surface::hidden());
        window.push_event(ui_subsystem_move(112.0f, 60.0f));
        window.push_event(platform::event(platform::cursor_enter_event{.entered = false}));
        CONJURE_REQUIRE_OK(app.step_frame());
        editor.show_picture();
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(app.ui_capture() == ui_capture_flags::NONE);
        app.stop_game_ui();
    }

    TEST_CASE("ui_subsystem - every context on the game's picture is drawn, a preview is not") {
        ui_subsystem_editor editor = {};
        application &app = editor.app;
        editor.show_picture();
        CONJURE_REQUIRE_OK(app.start_game_ui(ui_subsystem_settings(app)));
        ui_subsystem_show_hud(app);
        CHECK(editor.stats().uiListsDrawn == 1);

        ui::ui_runtime &runtime = CONJURE_REQUIRE_NOT_NULL(app.context().ui);
        assets::asset_manager &assets = CONJURE_REQUIRE_NOT_NULL(app.context().assets);
        const std::optional<assets::asset_id> hud = assets.find("assets://ui/hud.ui.json");
        REQUIRE(hud.has_value());
        const core::result<assets::asset_handle> held =
          assets.load_blocking(*hud, assets::blocking_load_warning::EXPECTED);
        CONJURE_REQUIRE_OK(held);
        const ui::ui_document &document = CONJURE_REQUIRE_NOT_NULL(held.value().get<ui::ui_document>());
        const auto add = [&](ui::context_kind kind) {
            ui::context_desc desc = {};
            desc.surface = {.min = {32.0f, 0.0f}, .max = {64.0f, 64.0f}};
            desc.kind = kind;
            const core::result<ui::context_id> context = runtime.create_context(desc);
            CONJURE_REQUIRE_OK(context);
            const core::result<ui::instance_handle> screen = runtime.create_instance(context.value(), document);
            CONJURE_REQUIRE_OK(screen);
            CONJURE_REQUIRE_OK(runtime.show_screen(screen.value()));
            CONJURE_REQUIRE_OK(app.step_frame());
            return context.value();
        };
        auto &drawing = CONJURE_REQUIRE_NOT_NULL(app.context().renderer);
        renderer::render_target_desc desc = {};
        desc.size = {256, 144};
        desc.colourFormat = rhi::texture_format::RGBA8_UNORM;
        const auto second = drawing.create_render_target(desc);
        CONJURE_REQUIRE_OK(second);
        const auto bothPictures = [&]() {
            renderer::render_view view = {};
            view.target = *second;
            view.flags = renderer::view_flags::GAME_UI;
            drawing.submit_view(view);
            CONJURE_REQUIRE_OK(app.step_frame());
            CHECK(editor.stats().uiListsDrawn == 4);
            CHECK(editor.stats().uiListsRefused == 0);
        };
        const ui::context_id player = add(ui::context_kind::GAME);
        CHECK(editor.stats().uiListsDrawn == 2);
        CHECK(editor.stats().uiListsRefused == 0);
        CHECK(editor.stats().uiOnlyViews == 1);
        bothPictures();
        static_cast<void>(add(ui::context_kind::PREVIEW));
        CHECK(editor.stats().uiListsDrawn == 2);
        bothPictures();
        drawing.destroy_render_target(*second);

        // The player's screen alone still is the game's UI, and without it the picture is cleared once.
        CONJURE_REQUIRE_OK(runtime.destroy_instance(ui_subsystem_hud(app)));
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(app.game_ui_has_list());
        CHECK(editor.stats().uiListsDrawn == 1);
        CONJURE_REQUIRE_OK(runtime.destroy_context(player));
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK_FALSE(app.game_ui_has_list());
        CHECK(editor.stats().uiOnlyViews == 1);
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(editor.stats().uiOnlyViews == 0);
        app.stop_game_ui();
    }

    TEST_CASE("ui_subsystem - a pointer maps through the Game panel's picture at its pixel scale") {
        // 128 pixels shown in 64 window units: two pixels per unit. The button is the picture's top-left 64 x 36.
        ui_subsystem_editor editor(UI_SUBSYSTEM_SETTINGS, 128);
        application &app = editor.app;
        editor.show_picture();
        CONJURE_REQUIRE_OK(app.start_game_ui(ui_subsystem_settings(app)));
        ui_subsystem_show_hud(app);
        platform::null_backend &window = ui_subsystem_window(app);
        window.push_event(ui_subsystem_move(128.0f, 60.0f));       // pixel (56, 20)
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(app.ui_capture() == ui_capture_flags::POINTER);
        window.push_event(ui_subsystem_move(136.0f, 60.0f));       // pixel (72, 20), past the button
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(app.ui_capture() == ui_capture_flags::NONE);
        app.stop_game_ui();
    }

#if defined(CONJURE_BUILD_EDITOR) && CONJURE_BUILD_EDITOR
    TEST_CASE("ui_subsystem - a person's click on the Game panel's picture reaches the HUD once ImGui lets go") {
        // The editor's ImGui layer sees every pumped event before the game's UI does. Until the Game panel's handoff
        // takes effect at a NewFrame, ImGui wants the mouse, and the layer keeps the person's moves and presses.
        std::unique_ptr<imgui_layer> owned = std::make_unique<imgui_layer>();
        imgui_layer &imgui = *owned;
        ui_subsystem_editor editor(UI_SUBSYSTEM_SETTINGS, 128, std::move(owned));
        application &app = editor.app;
        editor.show_picture();
        CONJURE_REQUIRE_OK(app.start_game_ui(ui_subsystem_settings(app)));
        ui_subsystem_show_hud(app);
        ui::ui_runtime &runtime = CONJURE_REQUIRE_NOT_NULL(app.context().ui);
        const platform::input &input = CONJURE_REQUIRE_NOT_NULL(app.context().input);
        platform::null_backend &window = ui_subsystem_window(app);
        REQUIRE(imgui.context() != nullptr);

        // A handler of the HUD's Clicked event, as a game script's subscription is.
        const ui::instance_handle hud = ui_subsystem_hud(app);
        ui::member_index clicked = ui::NO_MEMBER;
        {
            const std::optional<assets::asset_id> id = app.context().assets->find("assets://ui/hud.ui.json");
            REQUIRE(id.has_value());
            const core::result<assets::asset_handle> document = app.context().assets->load_blocking(*id);
            CONJURE_REQUIRE_OK(document);
            const ui::ui_document &loaded = CONJURE_REQUIRE_NOT_NULL(document.value().get<ui::ui_document>());
            const ui::contract_event *event = loaded.contract().find_event("Clicked");
            REQUIRE(event != nullptr);
            clicked = event->index;
        }
        ui::subscription_desc subscription = {};
        subscription.instance = hud;
        subscription.event = clicked;
        subscription.managedSlot = 3;
        subscription.managedGeneration = 1;
        CONJURE_REQUIRE_OK(runtime.subscribe(subscription));

        // The frame pumps its events before its NewFrame recomputes WantCaptureMouse, so the value set here is the
        // one the layer reads during the next step, as the previous frame's NewFrame would have left it.
        const auto imgui_wants_mouse = [&imgui](bool wants) {
            ImGui::SetCurrentContext(imgui.context());
            ImGui::GetIO().WantCaptureMouse = wants;
        };
        const u64 queuedBefore = runtime.counters().occurrencesQueued;
        const u64 consumedBefore = imgui.stats().eventsConsumed;

        // ImGui holds the mouse: the move and the press stop at the layer. The release passes, but nothing is armed.
        imgui_wants_mouse(true);
        window.push_event(ui_subsystem_move(128.0f, 60.0f));       // pixel (56, 20), over the button
        window.push_event(ui_subsystem_button(platform::button_action::PRESS));
        window.push_event(ui_subsystem_button(platform::button_action::RELEASE));
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(imgui.stats().eventsConsumed == consumedBefore + 2);
        CHECK(app.ui_capture() == ui_capture_flags::NONE);
        CHECK(runtime.counters().occurrencesQueued == queuedBefore);

        // ImGui lets go: the person's next move reaches the UI through the picture's map, and the press over the
        // button stays with the UI instead of reaching the input state.
        imgui_wants_mouse(false);
        window.push_event(ui_subsystem_move(129.0f, 60.0f));       // pixel (58, 20)
        window.push_event(ui_subsystem_button(platform::button_action::PRESS));
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(imgui.stats().eventsConsumed == consumedBefore + 2);
        CHECK(app.ui_capture() == ui_capture_flags::POINTER);
        CHECK_FALSE(input.snapshot().is_mouse_button_down(platform::mouse_button::LEFT));
        CHECK(runtime.counters().occurrencesQueued == queuedBefore);

        // The release in a later frame is the click: the HUD emits Clicked once, for its handler.
        imgui_wants_mouse(false);
        window.push_event(ui_subsystem_button(platform::button_action::RELEASE));
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(runtime.counters().occurrencesQueued == queuedBefore + 1);
        std::vector<ui::event_delivery> records = {};
        std::vector<std::byte> payload = {};
        REQUIRE(runtime.take_events(records, payload) == 1);
        CHECK(records[0].instance == hud);
        CHECK(records[0].event == clicked);
        CHECK(records[0].managedSlot == subscription.managedSlot);
        CHECK(records[0].managedGeneration == subscription.managedGeneration);
        CHECK_FALSE(records[0].released);
        app.stop_game_ui();
    }
#endif

    TEST_CASE("ui_subsystem - Play starts the UI from the settings the editor hands over") {
        log_capture logs = {};
        logs.allow_errors();
        // The editor opened a project with no UI; the game maker's first UI document set ui.registry since.
        ui_subsystem_editor editor("", 64);
        application &app = editor.app;
        CHECK(app.current_ui_event_router() == nullptr);
        editor.show_picture();

        ui_project_settings missing = {};
        missing.registry = "assets://ui/missing.uiregistry.json";
        const core::result<void> failed = app.start_game_ui(missing);
        REQUIRE_FALSE(failed.has_value());
        CHECK(failed.get_error().generic_code() == core::error_code::NOT_FOUND);
        CHECK_FALSE(ui_subsystem_hud(app).is_valid());

        ui_project_settings settings = {};
        settings.registry = std::string(UI_SUBSYSTEM_REGISTRY_PATH);
        settings.defaultFont = "assets://fonts/none.font.json";
        CONJURE_REQUIRE_OK(app.start_game_ui(settings));
        CHECK(ui_subsystem_hud(app).is_valid());
        CHECK(app.current_ui_event_router() == &ui_subsystem_of(app));
        CHECK(logs.contains(core::log_level::ERR, "ui.default_font 'assets://fonts/none.font.json'"));

        // The router is in place: a press on the button is the UI's.
        ui_subsystem_show_hud(app);
        const platform::input &input = CONJURE_REQUIRE_NOT_NULL(app.context().input);
        platform::null_backend &window = ui_subsystem_window(app);
        window.push_event(ui_subsystem_move(110.0f, 60.0f));
        window.push_event(ui_subsystem_button(platform::button_action::PRESS));
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(app.ui_capture() == ui_capture_flags::POINTER);
        CHECK_FALSE(input.snapshot().is_mouse_button_down(platform::mouse_button::LEFT));
        app.stop_game_ui();
    }

    TEST_CASE("ui_subsystem - a steady frame of a shown HUD whose bound score text changes allocates nothing") {
        // A 256-pixel picture draws the 120-unit score label 16 pixels high, from the engine's font.
        ui_subsystem_editor editor(UI_SUBSYSTEM_SCORE_SETTINGS, 256, nullptr, UI_SUBSYSTEM_SCORE_HUD);
        application &app = editor.app;
        editor.show_picture();
        // The same editor before Play, with no instance, stays within the frame loop's recorded budget: a failure here
        // is not the UI's. The UI frame is held to this empty frame, so the UI adds nothing to it.
        CONJURE_REQUIRE_OK(app.step_frame());
        CONJURE_REQUIRE_OK(app.step_frame());
        u64 emptyFrame = 0;
        for (u32 frame = 0; frame < 3; ++frame) {
            allocation_scope scope = {};
            CONJURE_REQUIRE_OK(app.step_frame());
            emptyFrame = std::max(emptyFrame, scope.allocation_count());
        }
        CHECK_MESSAGE(
          emptyFrame <= EMPTY_FRAME_ALLOCATION_BUDGET,
          "the editor's empty frame allocated " << emptyFrame << " block(s); the recorded frame-loop budget is "
            << EMPTY_FRAME_ALLOCATION_BUDGET << " (09_cross_area_resolutions.md 4 item 15a)"
        );

        CONJURE_REQUIRE_OK(app.start_game_ui(ui_subsystem_settings(app)));
        ui_subsystem_show_hud(app);
        ui::ui_runtime &runtime = CONJURE_REQUIRE_NOT_NULL(app.context().ui);
        const ui::instance_handle hud = ui_subsystem_hud(app);
        u64 contractHash = 0;
        {
            const std::optional<assets::asset_id> id = app.context().assets->find("assets://ui/hud.ui.json");
            REQUIRE(id.has_value());
            const core::result<assets::asset_handle> document = app.context().assets->load_blocking(*id);
            CONJURE_REQUIRE_OK(document);
            const ui::ui_document &loaded = CONJURE_REQUIRE_NOT_NULL(document.value().get<ui::ui_document>());
            const ui::contract_property *score = loaded.contract().find_property("Score");
            REQUIRE(score != nullptr);
            REQUIRE(score->index == 0);
            contractHash = loaded.contract_hash();
        }
        // Scores of the same digits: every write changes the text, and no write needs a glyph not drawn before.
        const auto write_score = [&runtime, hud, contractHash](u32 frame) {
            const i32 score = frame % 2 == 0 ? 12 : 21;
            CONJURE_REQUIRE_OK(runtime.set_value(hud, contractHash, 0, ui::value_view::of_int(score)));
        };

        // Both slots of the render scene pair get their list, and publish, update, layout, paint and extract warm up,
        // with both scores laid out and their glyphs rasterised.
        for (u32 frame = 0; frame < 4; ++frame) {
            write_score(frame);
            CONJURE_REQUIRE_OK(app.step_frame());
        }
        REQUIRE(app.game_ui_has_list());
        const text::glyph_pool_stats &glyphs = runtime.glyph_pool().stats();
        CHECK(glyphs.glyphsRasterised > 0);
        const u64 rasterisedBefore = glyphs.glyphsRasterised;
        for (u32 frame = 0; frame < 3; ++frame) {
            CAPTURE(frame);
            const u64 paintsBefore = runtime.counters().paintsRun;
            // The last warm-up frame wrote 21, so each measured frame changes the score, the write included.
            allocation_scope scope = {};
            write_score(frame);
            CONJURE_REQUIRE_OK(app.step_frame());
            const u64 allocations = scope.allocation_count();
            CHECK_MESSAGE(
              allocations <= emptyFrame,
              "a steady UI frame allocated " << allocations << " block(s); the empty frame " << emptyFrame
            );
            // The frame painted the new score from cached glyphs and extracted its text.
            CHECK(runtime.counters().paintsRun == paintsBefore + 1);
            const ui::draw_data &painted = CONJURE_REQUIRE_NOT_NULL(runtime.draw_data_of(ui::GAME_CONTEXT));
            CHECK(std::ranges::any_of(painted.commands, [](const ui::draw_command &command) {
                return command.material == ui::draw_material::COVERAGE_TEXT;
            }));
        }
        CHECK(glyphs.glyphsRasterised == rasterisedBefore);
        CHECK(glyphs.fullPoolTofu == 0);
        CHECK(app.game_ui_has_list());
        app.stop_game_ui();
    }

    TEST_CASE("ui_subsystem - a framed picture's UI is drawn in the picture, between black bars [gpu]") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        REQUIRE_FALSE(engine_test::shader_directory().empty());
        log_capture logs = {};
        temp_directory directory("engine_ui_subsystem_offscreen_framed");
        application app(ui_subsystem_project(
          directory,
          engine_test::software_offscreen_config(101, 64),
          std::string(UI_SUBSYSTEM_SETTINGS) + R"(, "window": {"aspect_ratio": "1:1"})"
        ));
        CONJURE_REQUIRE_OK(app.initialise());
        ui_subsystem_show_hud(app);
        CONJURE_REQUIRE_OK(app.step_frame());

        // The red root panel covers the 64 x 64 picture from x = 18, and nothing beside it; the button in its top left
        // corner paints nothing.
        const core::result<core::image> readBack = app.read_back_offscreen();
        CONJURE_REQUIRE_OK(readBack);
        REQUIRE(readBack.value().width() == 101);
        const core::rgba8 red = core::rgba8{255, 0, 0, 255};
        const core::rgba8 black = core::rgba8{0, 0, 0, 255};
        CHECK(readBack.value().pixel(17, 60) == black);
        CHECK(readBack.value().pixel(18, 60) == red);
        CHECK(readBack.value().pixel(81, 60) == red);
        CHECK(readBack.value().pixel(82, 60) == black);
        CHECK(readBack.value().pixel(0, 0) == black);
        CHECK(readBack.value().pixel(100, 63) == black);
        CHECK(logs.count(core::log_level::ERR) == 0);
        app.shutdown();
    }

    TEST_CASE("regression - #284 a baked font's pages upload once at load, are drawn from, and go at its unload") {
        std::string_view render = {};
        SUBCASE("SDF") {
            render = UI_SUBSYSTEM_SDF;
        }
        SUBCASE("RASTER") {
            render = UI_SUBSYSTEM_RASTER;
        }
        const log_capture logs = {};
        ui_subsystem_editor editor(UI_SUBSYSTEM_BAKED_SETTINGS, 256, nullptr, UI_SUBSYSTEM_BAKED_HUD, render);
        application &app = editor.app;
        const ui_subsystem &subsystem = ui_subsystem_of(app);
        assets::asset_manager &assets = CONJURE_REQUIRE_NOT_NULL(app.context().assets);
        const std::optional<assets::asset_id> font = assets.find(UI_SUBSYSTEM_BAKED_FONT);
        REQUIRE(font.has_value());
        const auto identity = [&assets, &font]() {
            return CONJURE_REQUIRE_NOT_NULL(assets.bind<text::font_family>(*font).get()).identity();
        };
        editor.show_picture();
        CONJURE_REQUIRE_OK(app.start_game_ui(ui_subsystem_settings(app)));
        ui_subsystem_show_hud(app);

        // The frame the label shows in draws it: one command, from the texture its page got when the font loaded.
        const u64 loaded = identity();
        const renderer::gpu_texture_id page = subsystem.font_page(loaded, 0);
        REQUIRE(page.is_valid());
        CHECK_FALSE(subsystem.font_page(loaded, 0xFFFF).is_valid());
        CHECK_FALSE(subsystem.font_page(0, 0).is_valid());
        CHECK(editor.stats().uploadsCompleted >= 1);
        CHECK(editor.stats().uiListsDrawn == 1);
        CHECK(editor.stats().drawCalls == 1);
        CHECK(app.context().ui->glyph_pool().page_count() == 0);
        const ui::draw_data &drawn = CONJURE_REQUIRE_NOT_NULL(app.context().ui->draw_data_of(ui::GAME_CONTEXT));
        REQUIRE(drawn.commands.size() == 1);
        CHECK(drawn.commands[0].glyphs.from == ui::glyph_page_ref::source::FONT_PAGE);
        CHECK(drawn.commands[0].glyphs.family == loaded);

        // Nothing is uploaded again, and a frame with the text on it allocates nothing.
        for (u32 frame = 0; frame < 4; ++frame) {
            CONJURE_REQUIRE_OK(app.step_frame());
        }
        for (u32 frame = 0; frame < 3; ++frame) {
            allocation_scope scope = {};
            CONJURE_REQUIRE_OK(app.step_frame());
            const u64 allocations = scope.allocation_count();
            CHECK(allocations <= EMPTY_FRAME_ALLOCATION_BUDGET);
            CHECK(editor.stats().uploadsCompleted == 0);
            CHECK(editor.stats().drawCalls == 1);
        }
        CHECK(subsystem.font_page(loaded, 0) == page);

        // A saved font is another payload: its pages come, the old ones go, and the text is drawn from the new.
        ui_subsystem_write_baked_font(
          editor.directory,
          render == UI_SUBSYSTEM_SDF ? R"("mode": "SDF", "sdf": {"bakeEmPx": 40, "spreadPx": 8})"
                                     : R"("mode": "RASTER", "raster": {"sizes": [40], "scales": [1]})"
        );
        assets::asset_database &database = CONJURE_REQUIRE_NOT_NULL(app.context().assetDatabase);
        CONJURE_REQUIRE_OK(database.scan());
        CONJURE_REQUIRE_OK(database.import_stale(CONJURE_REQUIRE_NOT_NULL(app.context().jobs)));
        assets.reload(*font);
        CONJURE_REQUIRE_OK(engine_test::step_until(app, [&identity, loaded]() {
            return identity() != loaded;
        }));
        CONJURE_REQUIRE_OK(app.step_frame());
        const u64 reloaded = identity();
        CHECK_FALSE(subsystem.font_page(loaded, 0).is_valid());
        CHECK(subsystem.font_page(reloaded, 0).is_valid());
        CHECK(subsystem.font_page(reloaded, 0) != page);
        CHECK(editor.stats().drawCalls == 1);

        // Stop lets go of the font; once it is unloaded its textures are gone.
        app.stop_game_ui();
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(subsystem.font_page(reloaded, 0).is_valid());
        CHECK(assets.collect() >= 1);
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(assets.state_of(*font) == assets::asset_state::UNLOADED);
        CHECK_FALSE(subsystem.font_page(reloaded, 0).is_valid());
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("ui_subsystem - a headless runtime draws text of an SDF font from its baked page [gpu]") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        REQUIRE_FALSE(engine_test::shader_directory().empty());
        const log_capture logs = {};
        temp_directory directory("engine_ui_subsystem_sdf_offscreen");
        ui_subsystem_write_baked_font(directory, UI_SUBSYSTEM_SDF);
        application app(
          ui_subsystem_project(
            directory,
            engine_test::software_offscreen_config(256, 144),
            UI_SUBSYSTEM_BAKED_SETTINGS,
            UI_SUBSYSTEM_REGISTRY,
            UI_SUBSYSTEM_BAKED_HUD
          )
        );
        CONJURE_REQUIRE_OK(app.initialise());
        ui_subsystem_show_hud(app);
        CONJURE_REQUIRE_OK(app.step_frame());
        const core::result<core::image> readBack = app.read_back_offscreen();
        CONJURE_REQUIRE_OK(readBack);
        // White text, 64 pixels high, over the black picture: some pixels are inside a letter, more are outside.
        u32 inside = 0;
        u32 outside = 0;
        for (u32 y = 0; y < readBack.value().height(); ++y) {
            for (u32 x = 0; x < readBack.value().width(); ++x) {
                const u8 red = readBack.value().pixel(x, y).r;
                inside += red == 255 ? 1u : 0u;
                outside += red == 0 ? 1u : 0u;
            }
        }
        CHECK(inside > 500);
        CHECK(outside > inside);
        CHECK(logs.count(core::log_level::ERR) == 0);
        app.shutdown();
    }

    TEST_CASE("ui_subsystem - a pixel font at twice its baked size draws full and empty pixels only [gpu]") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        REQUIRE_FALSE(engine_test::shader_directory().empty());
        const log_capture logs = {};
        temp_directory directory("engine_ui_subsystem_pixels_offscreen");
        ui_subsystem_write_baked_font(directory, UI_SUBSYSTEM_PIXELS);
        application app(
          ui_subsystem_project(
            directory,
            engine_test::software_offscreen_config(256, 144),
            UI_SUBSYSTEM_BAKED_SETTINGS,
            UI_SUBSYSTEM_REGISTRY,
            UI_SUBSYSTEM_BAKED_HUD
          )
        );
        CONJURE_REQUIRE_OK(app.initialise());
        ui_subsystem_show_hud(app);
        CONJURE_REQUIRE_OK(app.step_frame());
        const core::result<core::image> readBack = app.read_back_offscreen();
        CONJURE_REQUIRE_OK(readBack);
        // White text, 64 pixels high, over the black picture, from images of 32: a bilinear sample would be grey at
        // every edge.
        u32 inside = 0;
        u32 between = 0;
        for (u32 y = 0; y < readBack.value().height(); ++y) {
            for (u32 x = 0; x < readBack.value().width(); ++x) {
                const u8 red = readBack.value().pixel(x, y).r;
                inside += red == 255 ? 1u : 0u;
                between += red != 0 && red != 255 ? 1u : 0u;
            }
        }
        CHECK(inside > 500);
        CHECK(between == 0);
        CHECK(logs.count(core::log_level::ERR) == 0);
        app.shutdown();
    }

    TEST_CASE("ui_subsystem - a headless runtime draws its UI onto the off-screen target with no camera [gpu]") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        REQUIRE_FALSE(engine_test::shader_directory().empty());
        log_capture logs = {};
        temp_directory directory("engine_ui_subsystem_offscreen");
        application app(ui_subsystem_project(directory, engine_test::software_offscreen_config(64, 64)));
        CONJURE_REQUIRE_OK(app.initialise());
        ui_subsystem_show_hud(app);
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(app.game_ui_has_list());
        const renderer::render_stats &stats = CONJURE_REQUIRE_NOT_NULL(app.context().renderer).stats();
        CHECK(stats.uiListsDrawn == 1);
        CHECK(stats.uiOnlyViews == 1);

        // The red root panel fills the picture outside the button, which paints nothing.
        const core::result<core::image> readBack = app.read_back_offscreen();
        CONJURE_REQUIRE_OK(readBack);
        const core::rgba8 corner = readBack.value().pixel(60, 60);
        CHECK(corner.r == 255);
        CHECK(corner.g == 0);
        CHECK(corner.b == 0);
        CHECK(corner.a == 255);
        CHECK(logs.count(core::log_level::ERR) == 0);
        app.shutdown();
    }
#endif

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("ui_subsystem - scripting takes a click as a PENDING record and a gone instance as a RELEASED one") {
        temp_directory directory("engine_ui_subsystem_events");
        engine_config config = engine_test::inline_config();
        config.scripting.enabled = true;
        config.scripting.required = true;
        config.scripting.useNullHost = true;
        config.scripting.hotReload = false;
        application app(ui_subsystem_project(directory, config));
        CONJURE_REQUIRE_OK(app.initialise());
        REQUIRE(app.context().scripting != nullptr);
        ui_subsystem &subsystem = ui_subsystem_of(app);
        ui::ui_runtime &runtime = CONJURE_REQUIRE_NOT_NULL(app.context().ui);

        const ui::instance_handle hud = ui_subsystem_hud(app);
        ui::member_index clicked = ui::NO_MEMBER;
        {
            const std::optional<assets::asset_id> id = app.context().assets->find("assets://ui/hud.ui.json");
            REQUIRE(id.has_value());
            const core::result<assets::asset_handle> document = app.context().assets->load_blocking(*id);
            CONJURE_REQUIRE_OK(document);
            const ui::ui_document &loaded = CONJURE_REQUIRE_NOT_NULL(document.value().get<ui::ui_document>());
            const ui::contract_event *event = loaded.contract().find_event("Clicked");
            REQUIRE(event != nullptr);
            clicked = event->index;
        }
        ui::subscription_desc subscription = {};
        subscription.instance = hud;
        subscription.event = clicked;
        subscription.managedSlot = 7;
        subscription.managedGeneration = 1;
        CONJURE_REQUIRE_OK(runtime.subscribe(subscription));
        ui_subsystem_show_hud(app);
        CHECK(subsystem.event_counters().recordsTaken == 0);

        platform::null_backend &window = ui_subsystem_window(app);
        const math::vec2 size = ui_subsystem_size(window);
        window.push_event(ui_subsystem_move(size.x * 0.2f, size.y * 0.2f));
        window.push_event(ui_subsystem_button(platform::button_action::PRESS));
        window.push_event(ui_subsystem_button(platform::button_action::RELEASE));
        CONJURE_REQUIRE_OK(app.step_frame());
        const ui_event_counters clickedCounters = subsystem.event_counters();
        CHECK(clickedCounters.recordsTaken == 1);
        const auto returned = [](const ui_event_counters &counters, conjure_ui_event_status status) {
            return counters.returnedByStatus[static_cast<usize>(status)];
        };
        // Managed answers the PENDING record (the null host delivers it once its runtime is ready).
        CHECK(
          returned(clickedCounters, conjure_ui_event_status::PENDING)
            + returned(clickedCounters, conjure_ui_event_status::DELIVERED)
          == 1
        );
        CHECK(returned(clickedCounters, conjure_ui_event_status::RELEASED) == 0);

        // The instance goes: its subscription comes back once, RELEASED, and nothing more after it.
        CONJURE_REQUIRE_OK(runtime.destroy_instance(hud));
        CONJURE_REQUIRE_OK(app.step_frame());
        CONJURE_REQUIRE_OK(app.step_frame());
        CHECK(subsystem.event_counters().recordsTaken == 2);
        CHECK(returned(subsystem.event_counters(), conjure_ui_event_status::RELEASED) == 1);
        app.shutdown();
    }
#endif

    TEST_CASE("ui_subsystem - a set ui.default_font is loaded and resident before the first instance") {
        log_capture logs = {};
        temp_directory directory("engine_ui_subsystem_default_font");
        application app(ui_subsystem_label_project(directory, UI_SUBSYSTEM_INTER));
        CONJURE_REQUIRE_OK(app.initialise());
        assets::asset_manager &assets = CONJURE_REQUIRE_NOT_NULL(app.context().assets);
        const std::optional<assets::asset_id> inter = assets.find(UI_SUBSYSTEM_INTER);
        REQUIRE(inter.has_value());
        // initialise() created the HUD: the family was there before it, with no frame run yet.
        REQUIRE(ui_subsystem_hud(app).is_valid());
        CHECK(assets.state_of(*inter) == assets::asset_state::LOADED);
        ui_subsystem_show_hud(app);
        for (u32 frame = 0; frame < 3; ++frame) {
            CONJURE_REQUIRE_OK(app.step_frame());
        }
        CHECK(assets.state_of(*inter) == assets::asset_state::LOADED);
        app.shutdown();
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("ui_subsystem - with no ui.default_font no family loads and a label with no font logs one ERROR") {
        log_capture logs = {};
        logs.allow_errors();
        temp_directory directory("engine_ui_subsystem_no_default");
        application app(ui_subsystem_label_project(directory, ""));
        CONJURE_REQUIRE_OK(app.initialise());
        assets::asset_manager &assets = CONJURE_REQUIRE_NOT_NULL(app.context().assets);
        const std::optional<assets::asset_id> inter = assets.find(UI_SUBSYSTEM_INTER);
        REQUIRE(inter.has_value());
        ui_subsystem_show_hud(app);
        for (u32 frame = 0; frame < 3; ++frame) {
            CONJURE_REQUIRE_OK(app.step_frame());
        }
        CHECK(assets.state_of(*inter) == assets::asset_state::UNLOADED);
        CHECK(logs.count(core::log_level::ERR) == 1);
        CHECK(ui_subsystem_errors_naming(logs, "ui.default_font") == 1);
        app.shutdown();
    }

    TEST_CASE("ui_subsystem - a ui.default_font that does not load logs one ERROR naming the key and the runtime adds "
              "none") {
        log_capture logs = {};
        logs.allow_errors();
        temp_directory directory("engine_ui_subsystem_broken_default");
        ui_subsystem_write(directory.path() / "assets" / "fonts" / "broken.font.json", R"({"format": "conjure.font"})");
        application app(ui_subsystem_label_project(directory, "assets://fonts/broken.font.json"));
        CONJURE_REQUIRE_OK(app.initialise());
        REQUIRE(ui_subsystem_hud(app).is_valid());
        ui_subsystem_show_hud(app);
        for (u32 frame = 0; frame < 3; ++frame) {
            CONJURE_REQUIRE_OK(app.step_frame());
        }
        // The import's ERROR and the subsystem's own; the runtime is handed the tofu family, so it reports nothing.
        CHECK(logs.count(core::log_level::ERR) == 2);
        CHECK(ui_subsystem_errors_naming(logs, "import of assets://fonts/broken.font.json failed") == 1);
        CHECK(ui_subsystem_errors_naming(logs, "ui.default_font 'assets://fonts/broken.font.json' did not load") == 1);
        CHECK(ui_subsystem_errors_naming(logs, "finds no default font") == 0);
        app.shutdown();
    }

    TEST_CASE("ui_subsystem - with the engine font fallback on, the engine font draws what a game's font lacks") {
        const log_capture logs = {};
        temp_directory directory("engine_ui_subsystem_engine_fallback");
        application app(ui_subsystem_two_script_project(directory));
        CONJURE_REQUIRE_OK(app.initialise());
        assets::asset_manager &assets = CONJURE_REQUIRE_NOT_NULL(app.context().assets);
        const std::optional<assets::asset_id> inter = assets.find(UI_SUBSYSTEM_INTER);
        REQUIRE(inter.has_value());
        CHECK(assets.state_of(*inter) == assets::asset_state::UNLOADED);

        ui_project_settings settings = ui_subsystem_settings(app);
        settings.engineFontFallback = true;
        CONJURE_REQUIRE_OK(app.start_game_ui(settings));
        CHECK(assets.state_of(*inter) == assets::asset_state::LOADED);
        ui_subsystem_show_hud(app);
        CHECK(ui_subsystem_text_commands(app, ui::glyph_page_ref::source::FONT_PAGE) == 1);
        CHECK(ui_subsystem_text_commands(app, ui::glyph_page_ref::source::DYNAMIC_POOL) == 1);
        CHECK_FALSE(logs.contains("TEXT_CHARACTER_MISSING"));
        app.stop_game_ui();

        // The next Play has it off: the letter draws as the missing-glyph box, which is no text command.
        settings.engineFontFallback = false;
        CONJURE_REQUIRE_OK(app.start_game_ui(settings));
        ui_subsystem_show_hud(app);
        CHECK(ui_subsystem_text_commands(app, ui::glyph_page_ref::source::FONT_PAGE) == 1);
        CHECK(ui_subsystem_text_commands(app, ui::glyph_page_ref::source::DYNAMIC_POOL) == 0);
        CHECK(logs.contains("TEXT_CHARACTER_MISSING: ") == static_cast<bool>(CONJURE_DEV_TOOLS_ENABLED));
        app.stop_game_ui();
        app.shutdown();
    }

    TEST_CASE("ui_subsystem - a game's text draws with its fonts when the start put their imports off") {
        const log_capture logs = {};
        temp_directory directory("engine_ui_subsystem_deferred_fonts");
        application_desc desc = ui_subsystem_two_script_project(directory);
        desc.config.assets.deferStartupImports = true;
        application app(std::move(desc));
        CONJURE_REQUIRE_OK(app.initialise());
        const assets::asset_database &database = CONJURE_REQUIRE_NOT_NULL(app.context().assetDatabase);
        assets::asset_manager &assets = CONJURE_REQUIRE_NOT_NULL(app.context().assets);
        const std::optional<assets::asset_id> pixel = assets.find("assets://fonts/pixel.font.json");
        const std::optional<assets::asset_id> inter = assets.find(UI_SUBSYSTEM_INTER);
        REQUIRE(pixel.has_value());
        REQUIRE(inter.has_value());
        CHECK(database.is_import_deferred(*pixel));
        CHECK(database.is_import_deferred(*inter));

        ui_project_settings settings = ui_subsystem_settings(app);
        settings.engineFontFallback = true;
        CONJURE_REQUIRE_OK(app.start_game_ui(settings));
        CHECK_FALSE(database.is_import_deferred(*pixel));
        CHECK_FALSE(database.is_import_deferred(*inter));
        CHECK(assets.state_of(*pixel) == assets::asset_state::LOADED);
        CHECK(assets.state_of(*inter) == assets::asset_state::LOADED);
        ui_subsystem_show_hud(app);
        CHECK(ui_subsystem_text_commands(app, ui::glyph_page_ref::source::FONT_PAGE) == 1);
        CHECK(ui_subsystem_text_commands(app, ui::glyph_page_ref::source::DYNAMIC_POOL) == 1);
        CHECK_FALSE(logs.contains("TEXT_CHARACTER_MISSING"));
        CHECK(logs.count(core::log_level::ERR) == 0);
        app.stop_game_ui();
        app.shutdown();
    }

    TEST_CASE("ui_subsystem - a ui.default_font the editor learns of after startup is used and held at Play") {
        log_capture logs = {};
        logs.allow_errors();
        temp_directory directory("engine_ui_subsystem_late_default");
        constexpr std::string_view LATE_FONT = "assets://fonts/late.font.json";
        ui_subsystem_write(directory.path() / "assets" / "ui" / "label.ui.json", UI_SUBSYSTEM_LABEL);
        const std::string settings = std::format(
          R"("ui": {{"registry": "{}", "default_font": "{}"}})",
          UI_SUBSYSTEM_REGISTRY_PATH,
          LATE_FONT
        );
        engine_config config = engine_test::inline_config();
        config.editor = true;
        application app(ui_subsystem_project(directory, config, settings, UI_SUBSYSTEM_LABEL_REGISTRY));
        CONJURE_REQUIRE_OK(app.initialise());
        CHECK(ui_subsystem_errors_naming(logs, "ui.default_font 'assets://fonts/late.font.json'") == 1);

        // The game maker then adds the font, and the editor imports it.
        ui_subsystem_write(
          directory.path() / "assets" / "fonts" / "late.font.json",
          R"({"format": "conjure.font", "version": 1, "faces": {"regular": "late.ttf"}, "render": {"mode": "DYNAMIC"}})"
        );
        std::error_code copyError = {};
        std::filesystem::copy_file(
          core::executable_directory() / "engine" / "fonts" / "inter" / "Inter-Regular.ttf",
          directory.path() / "assets" / "fonts" / "late.ttf",
          copyError
        );
        REQUIRE_FALSE(copyError);
        assets::asset_database &database = CONJURE_REQUIRE_NOT_NULL(app.context().assetDatabase);
        CONJURE_REQUIRE_OK(database.scan());
        CONJURE_REQUIRE_OK(database.import_stale(CONJURE_REQUIRE_NOT_NULL(app.context().jobs)));
        assets::asset_manager &assets = CONJURE_REQUIRE_NOT_NULL(app.context().assets);
        const std::optional<assets::asset_id> late = assets.find(LATE_FONT);
        REQUIRE(late.has_value());

        CONJURE_REQUIRE_OK(app.start_game_ui(ui_subsystem_settings(app)));
        REQUIRE(ui_subsystem_hud(app).is_valid());
        CHECK(assets.state_of(*late) == assets::asset_state::LOADED);
        ui_subsystem_show_hud(app);
        for (u32 frame = 0; frame < 3; ++frame) {
            CONJURE_REQUIRE_OK(app.step_frame());
        }
        CHECK(ui_subsystem_errors_naming(logs, "finds no default font") == 0);
        CHECK(logs.count(core::log_level::ERR) == 1);
        app.stop_game_ui();
        app.shutdown();
    }
}
