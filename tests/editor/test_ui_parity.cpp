#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"
#include "conjure/testing/test_assets.h"
#include "conjure/testing/test_environment.h"
#include "editor_test_support.h"

#include "ui/draw_test_support.h"
#include "ui/picture_test_support.h"

#include "conjure/core/json/document.h"
#include "conjure/core/math.h"
#include "conjure/core/types.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/ui/imgui_frame_scope.h"
#include "conjure/editor/ui/panels/game_panel.h"
#include "conjure/editor/ui/panels/viewport_panel.h"
#include "conjure/engine/application.h"
#include "conjure/engine/application_desc.h"
#include "conjure/engine/engine_config.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "renderer_test_support.h"

    #include "conjure/assets/asset_cache.h"
    #include "conjure/assets/asset_database.h"
    #include "conjure/assets/asset_manager.h"
    #include "conjure/assets/asset_pack.h"
    #include "conjure/assets/asset_source.h"
    #include "conjure/assets/asset_types.h"
    #include "conjure/core/image.h"
    #include "conjure/core/log.h"
    #include "conjure/core/result.h"
    #include "conjure/core/vfs/native_file_system.h"
    #include "conjure/ecs/component_registry.h"
    #include "conjure/ecs/entity.h"
    #include "conjure/ecs/world.h"
    #include "conjure/editor/protocol/protocol_message.h"
    #include "conjure/editor/screenshot_service.h"
    #include "conjure/engine/engine_context.h"
    #include "conjure/engine/export.h"
    #include "conjure/engine/project.h"
    #include "conjure/engine/ui_event_router.h"
    #include "conjure/renderer/components.h"
    #include "conjure/renderer/render_scene.h"
    #include "conjure/renderer/render_target.h"
    #include "conjure/renderer/renderer.h"
    #include "conjure/renderer/ui_draw_list.h"
    #include "conjure/rhi/backend.h"
    #include "conjure/rhi/device.h"
    #include "conjure/rhi/texture_format.h"
    #include "conjure/scene/components.h"
    #include "conjure/scene/register.h"
    #include "conjure/text/register.h"
    #include "conjure/ui/draw_data.h"
    #include "conjure/ui/handles.h"
    #include "conjure/ui/register.h"
    #include "conjure/ui/ui_runtime.h"
    #include "editor/core/scene_view.h"
    #include "engine/engine_services.h"
    #include "engine/subsystems/renderer_components.h"
    #include "engine/subsystems/renderer_subsystem.h"
    #include "engine/subsystems/rhi_subsystem.h"

    #include <imgui.h>

    #include <algorithm>
    #include <cmath>
    #include <filesystem>
    #include <format>
    #include <memory>
    #include <optional>
    #include <string>
    #include <string_view>
    #include <system_error>
    #include <utility>
    #include <vector>
#endif

// The parity suite's first row (docs/design/19_ui_system.md 21.8, D45, 13.8): every target a game's UI draws into is
// display-referred, and the pass stream ends tonemap, blit, ui_pass, so UI blends in display space after the scene is
// encoded, as soft_raster and every authoring tool blend it. On the null device, so every pull request runs it:
//
//   - a runtime configuration: the swapchain format is RGBA8_UNORM, and the headless runtime's off-screen target, its
//     stand-in, has it too; a UI list into the view the extraction made for the main camera draws after its blit;
//   - the editor's Game panel: its picture's target is RGBA8_UNORM and a UI list into it draws after its blit, while
//     a list into the Scene panel's RGBA8_SRGB target (no game UI there) is refused with one WARN naming
//     UI_TARGET_NOT_DISPLAY_REFERRED;
//   - a view.screenshot: its target is RGBA8_UNORM and a UI list into it draws after its blit.
//
// Preview targets join in U4b. These cases hand the renderer a hand-built list for the target the configuration made.
//
// Rows 2, 3 and two paths of row 5 run on the game UI fixture tests/assets/projects/ui_hud:
//
//   - one project state painted by an application with a runtime configuration and by one with an editor
//     configuration (the game UI started as Play starts it, on a Game panel surface of the window's size) gives
//     byte-identical ui::draw_data;
//   - the editor's export of the project packs every UI document, registry and font with the payload hash its cache
//     holds for that asset;
//   - [gpu], on WARP wherever the software adapter exists (it skips with 77 elsewhere): the HUD at 1280 x 720 drawn
//     by a headless runtime into its RGBA8_UNORM off-screen target, the swapchain's stand-in, and by a headless editor
//     in Play through view.screenshot's game camera, an editor scene_view target as the Game panel draws into, read
//     back byte for byte the same. A headless editor draws no panels, so the screenshot service's game view stands in
//     for the Game panel's picture.

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::ui;
using namespace conjure::testing;

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER

namespace {

    constexpr std::string_view UI_PARITY_REFUSAL = "UI_TARGET_NOT_DISPLAY_REFERRED";

    /// <summary>
    /// A UI list of one solid quad into 'target' (renderer::render_scene::add_ui_list), inside any target of at least
    /// 16 x 16 pixels.
    /// </summary>
    void ui_parity_add_list(renderer::render_scene &scene, renderer::render_target_id target) {
        renderer::ui_draw_list &list = scene.add_ui_list();
        list.target = target;
        const u32 colour = 0xC0F0A040u;
        list.vertices = {
          {math::vec2(2.0f, 2.0f), math::vec2(0.0f), colour, 0},
          {math::vec2(14.0f, 2.0f), math::vec2(0.0f), colour, 0},
          {math::vec2(14.0f, 14.0f), math::vec2(0.0f), colour, 0},
          {math::vec2(2.0f, 14.0f), math::vec2(0.0f), colour, 0},
        };
        list.indices = {0, 1, 2, 0, 2, 3};
        renderer::ui_draw_command command = {};
        command.clip = math::rect{math::vec2(0.0f), math::vec2(16.0f)};
        command.indexCount = 6;
        list.commands.push_back(command);
    }

    /// <summary>
    /// The executed passes of the last frame, for the failure message.
    /// </summary>
    [[nodiscard]] std::string ui_parity_stream(const renderer::render_stats &stats) {
        std::string stream = "";
        for (const char *pass : stats.passNames) {
            stream += std::format("{} ", pass);
        }
        return stream;
    }

    /// <summary>
    /// True when the last frame's pass stream ends tonemap, blit, ui_pass: the scene encoded into the
    /// display-referred target, then the UI over it.
    /// </summary>
    [[nodiscard]] bool ui_parity_ends_with_ui(const renderer::render_stats &stats) {
        const usize count = stats.passNames.size();
        if (count < 3) {
            return false;
        }
        return std::string_view(stats.passNames[count - 3]) == "tonemap"
          && std::string_view(stats.passNames[count - 2]) == "blit"
          && std::string_view(stats.passNames[count - 1]) == "ui_pass";
    }

    /// <summary>
    /// The colour format of a target of 'instance', or the case fails.
    /// </summary>
    [[nodiscard]] rhi::texture_format ui_parity_format(
      renderer::renderer &instance,
      renderer::render_target_id target
    ) {
        const renderer::render_target *found = instance.get_render_target(target);
        REQUIRE(found != nullptr);
        return found->desc().colourFormat;
    }

    /// <summary>
    /// A headless runtime's renderer subsystem on the null device with an off-screen target of 64 x 32.
    /// engine_config::validate allows the target on a real device only; the subsystem creates it on any device, so
    /// the null device stands in for the real one here and every pull request runs the case. Started at
    /// construction, shut down at destruction.
    /// </summary>
    class ui_parity_runtime {
        public:
            engine::engine_services services = {};
            engine::engine_config config = engine::engine_config::headless_defaults();
            engine::engine_context context = {};
            std::unique_ptr<engine::renderer_subsystem> subsystem = nullptr;
            std::unique_ptr<ecs::world> world = nullptr;

        public:
            ui_parity_runtime() {
                config.rendering.enabled = true;
                config.rendering.backend = engine::rhi_backend_choice::NULL_DEVICE;
                config.rendering.gpuValidation = engine::gpu_validation_level::OFF;
                config.rendering.shaderDirectory = renderer_support::shader_directory();
                config.rendering.offscreenWidth = 64;
                config.rendering.offscreenHeight = 32;
                config.scripting.enabled = false;
                services.components = std::make_unique<ecs::component_registry>();
                CONJURE_REQUIRE_OK(scene::register_components(*services.components));
                assets::asset_manager_desc assetDesc = {};
                assetDesc.jobs = &services.jobs;
                assetDesc.source = std::make_unique<assets::memory_asset_source>();
                services.assetManager = std::make_unique<assets::asset_manager>(std::move(assetDesc));
                rhi::device_desc deviceDesc = {};
                deviceDesc.backend = rhi::graphics_backend::NULL_DEVICE;
                core::result<std::unique_ptr<rhi::device>> device = rhi::device::create(deviceDesc);
                CONJURE_REQUIRE_OK(device);
                services.device = std::move(device).value();
                context.config = &config;
                context.components = services.components.get();
                context.assets = services.assetManager.get();
                context.device = services.device.get();
                subsystem = std::make_unique<engine::renderer_subsystem>(services);
                CONJURE_REQUIRE_OK(subsystem->startup(context));
                world = std::make_unique<ecs::world>(*services.components);
                context.world = world.get();
            }

            ~ui_parity_runtime() {
                context.world = nullptr;
                world.reset();
                if (subsystem != nullptr) {
                    subsystem->shutdown(context);
                }
            }

            ui_parity_runtime(const ui_parity_runtime &) = delete;
            ui_parity_runtime &operator=(const ui_parity_runtime &) = delete;
    };

    // The size the HUD is drawn at by the draw-data rows (the null window's) and by the pixel row.
    constexpr u32 UI_PARITY_HUD_WIDTH = 640;
    constexpr u32 UI_PARITY_HUD_HEIGHT = 360;
    constexpr u32 UI_PARITY_PIXEL_WIDTH = 1280;
    constexpr u32 UI_PARITY_PIXEL_HEIGHT = 720;

    /// <summary>
    /// Copies tests/assets/projects/ui_hud into 'directory'/ui_hud: the asset scan writes beside the sources.
    /// </summary>
    [[nodiscard]] std::filesystem::path ui_parity_copy_hud(const temp_directory &directory) {
        const std::filesystem::path target = directory.path() / "ui_hud";
        std::error_code status = {};
        std::filesystem::copy(repo_asset("projects/ui_hud"), target, std::filesystem::copy_options::recursive, status);
        REQUIRE_MESSAGE(!status, "copying the ui_hud project failed: " << status.message());
        return target;
    }

    /// <summary>
    /// An application over the HUD project, headless with no script runtime and the renderer on the null device, or
    /// on the software adapter with an off-screen target when 'pixels' is set; an editor configuration with 'editor'.
    /// </summary>
    [[nodiscard]] engine::application_desc ui_parity_hud_desc(
      const std::filesystem::path &projectDirectory,
      bool editor,
      bool pixels
    ) {
        core::result<engine::project> loaded = engine::project::load(projectDirectory);
        CONJURE_REQUIRE_OK(loaded);
        engine::application_desc desc = {};
        desc.config = engine::engine_config::headless_defaults();
        desc.config.logLevel = core::log_level::WARN;
        desc.config.modules.enginePlugins = false;
        desc.config.projectPath = loaded.value().root_directory();
        loaded.value().apply_to(desc.config);
        desc.config.editor = editor;
        desc.config.scripting.enabled = false;
        desc.config.window.width = UI_PARITY_HUD_WIDTH;
        desc.config.window.height = UI_PARITY_HUD_HEIGHT;
        desc.config.rendering.enabled = true;
        desc.config.rendering.backend = engine::rhi_backend_choice::NULL_DEVICE;
        desc.config.rendering.gpuValidation = engine::gpu_validation_level::OFF;
        desc.config.rendering.shaderDirectory = renderer_support::shader_directory();
        if (pixels) {
            desc.config.rendering.backend = CONJURE_PLATFORM_WINDOWS ? engine::rhi_backend_choice::D3D12
                                                                     : engine::rhi_backend_choice::VULKAN;
            desc.config.rendering.preferSoftwareAdapter = true;
            desc.config.rendering.offscreenWidth = UI_PARITY_PIXEL_WIDTH;
            desc.config.rendering.offscreenHeight = UI_PARITY_PIXEL_HEIGHT;
        }
        desc.project = std::move(loaded).value();
        return desc;
    }

    /// <summary>
    /// Shows the HUD registered as "Hud" and steps until a frame paints nothing new (at most eight frames), so every
    /// glyph it uses is in the pool.
    /// </summary>
    void ui_parity_show_hud(engine::application &application) {
        conjure::ui::ui_runtime &runtime = CONJURE_REQUIRE_NOT_NULL(application.context().ui);
        const conjure::ui::instance_handle hud = runtime.find_registered(conjure::ui::GAME_CONTEXT, "Hud");
        REQUIRE(hud.is_valid());
        CONJURE_REQUIRE_OK(runtime.show_screen(hud));
        CONJURE_REQUIRE_OK(application.step_frame());
        for (u32 frame = 0; frame < 8; ++frame) {
            const u64 paints = runtime.counters().paintsRun;
            CONJURE_REQUIRE_OK(application.step_frame());
            if (runtime.counters().paintsRun == paints) {
                return;
            }
        }
        FAIL("the HUD kept repainting for eight frames");
    }

    /// <summary>
    /// The GAME context's draw data as bytes: viewport, vertices, indices, then each command and text effect field by
    /// field (draw_command has padding, which is not part of the paint).
    /// </summary>
    [[nodiscard]] std::vector<std::byte> ui_parity_draw_bytes(engine::application &application) {
        conjure::ui::ui_runtime &runtime = CONJURE_REQUIRE_NOT_NULL(application.context().ui);
        const conjure::ui::draw_data &drawn = CONJURE_REQUIRE_NOT_NULL(runtime.draw_data_of(conjure::ui::GAME_CONTEXT));
        std::vector<std::byte> bytes = {};
        const auto append = [&bytes](const auto &value) {
            const auto *first = reinterpret_cast<const std::byte *>(&value);
            bytes.insert(bytes.end(), first, first + sizeof(value));
        };
        append(drawn.viewport);
        for (const conjure::ui::draw_vertex &vertex : drawn.vertices) {
            append(vertex);
        }
        for (const u32 index : drawn.indices) {
            append(index);
        }
        for (const conjure::ui::draw_command &command : drawn.commands) {
            append(command.clip);
            append(command.texture);
            append(command.glyphs.font);
            append(command.glyphs.page);
            append(command.glyphs.from);
            append(command.firstIndex);
            append(command.indexCount);
            append(command.material);
            append(command.effect);
        }
        for (const conjure::ui::text_effect &effect : drawn.effects) {
            append(effect.softness);
            append(effect.edgeGain);
        }
        REQUIRE_FALSE(drawn.commands.empty());
        return bytes;
    }
}

TEST_SUITE("editor/ui_parity") {

    TEST_CASE("ui_parity - every UI target is display-referred: with a runtime configuration the pass stream is "
              "tonemap, blit, ui_pass") {
        log_capture logs = {};
        // The window's swapchain, editor and runtime alike.
        CHECK(engine::rhi_subsystem::swapchain_format() == rhi::texture_format::RGBA8_UNORM);

        ui_parity_runtime runtime = {};
        REQUIRE(runtime.config.headless);
        REQUIRE_FALSE(runtime.config.editor);
        REQUIRE(runtime.subsystem->has_offscreen_target());
        renderer::renderer *instance = runtime.services.renderer.get();
        REQUIRE(instance != nullptr);

        // The main camera's view, as the runtime's extraction makes it: into the off-screen target.
        const core::result<ecs::entity> entity = runtime.world->create_entity();
        CONJURE_REQUIRE_OK(entity);
        renderer::camera_component camera = {};
        camera.isMain = true;
        CONJURE_REQUIRE_OK(runtime.world->add<renderer::camera_component>(entity.value(), camera));
        CONJURE_REQUIRE_OK(runtime.world->add<scene::render_world_transform>(entity.value()));
        renderer::render_scene scene = {};
        {
            engine::render_extract_runner extraction(runtime.context, *runtime.subsystem);
            extraction.run(scene);
        }
        REQUIRE(scene.views.size() == 1);
        const renderer::render_target_id target = scene.views[0].target;
        REQUIRE(target.is_valid());
        CHECK(ui_parity_format(*instance, target) == rhi::texture_format::RGBA8_UNORM);

        ui_parity_add_list(scene, target);
        CONJURE_REQUIRE_OK(instance->render(scene));
        const renderer::render_stats &stats = instance->stats();
        CAPTURE(ui_parity_stream(stats));
        CHECK(stats.viewsRendered == 1);
        CHECK(stats.uiListsDrawn == 1);
        CHECK(stats.uiListsRefused == 0);
        CHECK(stats.count("ui_pass") == 1);
        CHECK(ui_parity_ends_with_ui(stats));
        CHECK(renderer_support::warning_count(logs, UI_PARITY_REFUSAL) == 0);
    }

    TEST_CASE("ui_parity - every UI target is display-referred: the Game panel draws UI after its blit, the Scene "
              "panel's RGBA8_SRGB target is refused") {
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
        // The Scene panel learns its rectangle in the first frame, so the second draws both pictures.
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
        const renderer::render_view sceneView = drawn->views[0];
        const renderer::render_view gameView = drawn->views[1];
        REQUIRE(std::lround(sceneView.cameraPosition.z) == 10);
        REQUIRE(std::lround(gameView.cameraPosition.z) == 4);
        renderer::renderer &instance = fixture.window_renderer();
        CHECK(ui_parity_format(instance, sceneView.target) == rhi::texture_format::RGBA8_SRGB);
        CHECK(ui_parity_format(instance, gameView.target) == rhi::texture_format::RGBA8_UNORM);

        // The same two views with a UI list into each target: the Game panel's draws, the Scene panel's is refused.
        log_capture logs = {};
        renderer::render_scene scene = {};
        scene.views.push_back(sceneView);
        scene.views.push_back(gameView);
        ui_parity_add_list(scene, sceneView.target);
        ui_parity_add_list(scene, gameView.target);
        scene.frameIndex = drawn->frameIndex + 1;
        CONJURE_REQUIRE_OK(instance.render(scene));
        const renderer::render_stats &stats = instance.stats();
        CAPTURE(ui_parity_stream(stats));
        CHECK(stats.viewsRendered == 2);
        CHECK(stats.uiListsDrawn == 1);
        CHECK(stats.uiListsRefused == 1);
        CHECK(stats.count("ui_pass") == 1);
        // The Game view renders last (the order REQUIREd above), and the Scene view has no blit, so the stream's
        // last three passes are the Game view's.
        CHECK(ui_parity_ends_with_ui(stats));
        CHECK(renderer_support::warning_count(logs, UI_PARITY_REFUSAL) == 1);
    }

    TEST_CASE("ui_parity - every UI target is display-referred: a view.screenshot draws UI after its blit") {
        log_capture logs = {};
        temp_directory directory("editor_ui_parity_shot");
        engine::application_desc desc = {};
        desc.config = engine::engine_config::headless_defaults();
        desc.config.scripting.enabled = false;
        desc.config.rendering.enabled = true;
        desc.config.rendering.backend = engine::rhi_backend_choice::NULL_DEVICE;
        desc.config.rendering.gpuValidation = engine::gpu_validation_level::OFF;
        desc.config.logLevel = core::log_level::WARN;
        engine::application application(std::move(desc));
        CONJURE_REQUIRE_OK(application.initialise());
        renderer::renderer *instance = application.context().renderer;
        REQUIRE(instance != nullptr);
        {
            // Declared after the application so it is destroyed first, as editor_application does it. The null
            // device gets no backend from the context (no pixels), so the test installs the renderer's own.
            editor_context context(application, nullptr, editor_display_mode::HEADLESS_OFFSCREEN);
            context.screenshots().set_backend(make_renderer_screenshot_backend(context, *instance));
            std::optional<protocol_response> answer = std::nullopt;
            const u32 client = context.events().register_client({});
            context.register_response_sink(client, [&answer](const protocol_response &response) {
                answer = response;
            });
            protocol_request request = {};
            request.id = make_id(1);
            request.command = "view.screenshot";
            request.args = core::json::object({
              {"path", (directory.path() / "view.png").generic_string()},
              {"width", 48},
              {"height", 32},
            });
            request.clientId = client;
            CHECK_FALSE(context.dispatcher().dispatch(request).has_value());
            context.tick();
            CONJURE_REQUIRE_OK(application.step_frame());
            REQUIRE(instance->stats().views.size() == 1);
            const renderer::render_target_id target = instance->stats().views[0].target;
            CHECK(ui_parity_format(*instance, target) == rhi::texture_format::RGBA8_UNORM);

            // A view into the screenshot's target with a UI list: the UI draws after the blit.
            renderer::render_scene scene = {};
            renderer::render_view view = {};
            view.target = target;
            scene.views.push_back(view);
            ui_parity_add_list(scene, target);
            scene.frameIndex = instance->frame_count() + 1;
            CONJURE_REQUIRE_OK(instance->render(scene));
            {
                const renderer::render_stats &stats = instance->stats();
                CAPTURE(ui_parity_stream(stats));
                CHECK(stats.uiListsDrawn == 1);
                CHECK(stats.uiListsRefused == 0);
                CHECK(ui_parity_ends_with_ui(stats));
            }

            // The screenshot completes as any other (the PNG is written on a job: the wait is bounded by time).
            const bool answered = editor_test::step_until(
              [&application, &context]() {
                  CONJURE_REQUIRE_OK(application.step_frame());
                  context.tick();
              },
              [&answer]() { return answer.has_value(); }
            );
            REQUIRE(answered);
            CHECK_MESSAGE(answer->ok, answer->errorMessage);
            context.unregister_response_sink(client);
            context.events().unregister_client(client);
            // The engine goes while the context lives, as editor_application shuts down.
            application.shutdown();
        }
        CHECK(renderer_support::warning_count(logs, UI_PARITY_REFUSAL) == 0);
    }

    TEST_CASE("ui_parity - editor and runtime configurations paint identical draw data") {
        log_capture logs = {};
        temp_directory directory("editor_ui_parity_draw");
        const std::filesystem::path project = ui_parity_copy_hud(directory);

        std::vector<std::byte> runtimeBytes = {};
        {
            engine::application runtime(ui_parity_hud_desc(project, false, false));
            CONJURE_REQUIRE_OK(runtime.initialise());
            ui_parity_show_hud(runtime);
            runtimeBytes = ui_parity_draw_bytes(runtime);
            runtime.shutdown();
        }

        // The editor starts the game UI at Play from the project's settings and draws it on the Game panel's
        // surface, here as large as the runtime's window.
        engine::application editor(ui_parity_hud_desc(project, true, false));
        CONJURE_REQUIRE_OK(editor.initialise());
        const engine::project &opened = CONJURE_REQUIRE_NOT_NULL(editor.context().project);
        CONJURE_REQUIRE_OK(editor.start_game_ui(opened.description().ui));
        const math::vec2 size(static_cast<f32>(UI_PARITY_HUD_WIDTH), static_cast<f32>(UI_PARITY_HUD_HEIGHT));
        editor.set_game_ui_surface(engine::make_game_ui_surface(math::rect{math::vec2(0.0f), size}, size));
        ui_parity_show_hud(editor);
        const std::vector<std::byte> editorBytes = ui_parity_draw_bytes(editor);
        editor.stop_game_ui();
        editor.shutdown();

        CHECK(editorBytes.size() == runtimeBytes.size());
        CHECK(editorBytes == runtimeBytes);
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("ui_parity - editor cache and exported pack hold identical UI payloads") {
        log_capture logs = {};
        temp_directory directory("editor_ui_parity_pack");
        const std::filesystem::path project = ui_parity_copy_hud(directory);
        engine::application editor(ui_parity_hud_desc(project, true, false));
        CONJURE_REQUIRE_OK(editor.initialise());
        const std::filesystem::path outputDir = directory.path() / "out";
        {
            engine::export_pipeline pipeline(editor.context());
            engine::export_settings settings = {};
            settings.outputDirectory = outputDir;
            settings.buildNativeModule = false;
            settings.publishManaged = false;
            settings.copyRuntime = false;
            settings.copyShaders = false;
            CONJURE_REQUIRE_OK(pipeline.run(settings));
        }

        core::vfs::native_file_system files(outputDir / "cooked", true);
        assets::pack_reader pack = {};
        CONJURE_REQUIRE_OK(pack.open(files, "content.cpak"));
        const assets::asset_database &database = CONJURE_REQUIRE_NOT_NULL(editor.context().assetDatabase);
        const assets::asset_cache &cache = CONJURE_REQUIRE_NOT_NULL(database.cache());
        const std::vector<assets::asset_type_id> uiTypes = {
          assets::make_asset_type_id(conjure::ui::UI_DOCUMENT_TYPE_NAME),
          assets::make_asset_type_id(conjure::ui::UI_REGISTRY_TYPE_NAME),
          assets::make_asset_type_id(text::FONT_TYPE_NAME),
        };
        u32 compared = 0;
        for (const assets::pack_toc_entry &entry : pack.toc()) {
            if (std::ranges::find(uiTypes, entry.type) == uiTypes.end()) {
                continue;
            }
            CAPTURE(pack.name_of(entry));
            const core::result<assets::cooked_blob_header> cached = cache.read_header(entry.id);
            CONJURE_REQUIRE_OK(cached);
            CHECK(cached.value().payloadHash == entry.payloadHash);
            ++compared;
        }
        // The HUD document, its registry and the default family.
        CHECK(compared == 3);
        editor.shutdown();
        CHECK(logs.count(core::log_level::ERR) == 0);
    }

    TEST_CASE("ui_parity - three paths rasterise identical pixels: the runtime's off-screen target and the editor's "
              "game view [gpu]") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        temp_directory directory("editor_ui_parity_pixels");
        const std::filesystem::path project = ui_parity_copy_hud(directory);

        core::image runtimePicture = {};
        {
            engine::application runtime(ui_parity_hud_desc(project, false, true));
            CONJURE_REQUIRE_OK(runtime.initialise());
            ui_parity_show_hud(runtime);
            core::result<core::image> readBack = runtime.read_back_offscreen();
            CONJURE_REQUIRE_OK(readBack);
            runtimePicture = std::move(readBack).value();
            runtime.shutdown();
        }
        REQUIRE(runtimePicture.width() == UI_PARITY_PIXEL_WIDTH);
        REQUIRE(runtimePicture.height() == UI_PARITY_PIXEL_HEIGHT);
        // The HUD drew: its yellow icon (48 reference pixels in and 44 down, 48 square, at two thirds) is not the
        // root panel's colour at the centre.
        CHECK_FALSE(runtimePicture.pixel(48, 45) == runtimePicture.pixel(640, 360));

        // The same project opened in a headless editor on the software adapter, the HUD shown in Play.
        editor_test::headless_editor_options options = editor_test::offscreen_options(
          R"("ui": {"registry": "assets://ui/hud.uiregistry.json",)"
          R"( "default_font": "engine://fonts/inter/inter.font.json"})"
        );
        options.scripting = false;
        options.engineArguments = {"--software-adapter", "--gpu-validation", "off"};
        editor_test::headless_editor editor(options);
        const std::filesystem::path uiFolder = editor.project_directory() / "assets" / "ui";
        std::error_code copied = {};
        std::filesystem::copy(project / "assets" / "ui", uiFolder, std::filesystem::copy_options::recursive, copied);
        REQUIRE_FALSE(copied);
        for (const std::string_view source : {"assets://ui/hud.ui.json", "assets://ui/hud.uiregistry.json"}) {
            (void) editor.ok("asset.import", core::json::object({{"source", source}}));
        }
        (void) editor.ok("play.start");
        conjure::ui::ui_runtime &runtime = CONJURE_REQUIRE_NOT_NULL(editor.context().engine_context().ui);
        const conjure::ui::instance_handle hud = runtime.find_registered(conjure::ui::GAME_CONTEXT, "Hud");
        REQUIRE(hud.is_valid());
        CONJURE_REQUIRE_OK(runtime.show_screen(hud));
        editor.pump(8);
        const std::filesystem::path path = editor.project_directory() / "shots" / "hud.png";
        (void) editor.ok(
          "view.screenshot",
          core::json::object({
            {"path", path.generic_string()},
            {"camera", "game"},
            {"width", UI_PARITY_PIXEL_WIDTH},
            {"height", UI_PARITY_PIXEL_HEIGHT},
          })
        );
        (void) editor.ok("play.stop");
        const core::result<core::image> written = core::image::load_file(path);
        CONJURE_REQUIRE_OK(written);
        const core::image &editorPicture = written.value();
        REQUIRE(editorPicture.width() == UI_PARITY_PIXEL_WIDTH);
        REQUIRE(editorPicture.height() == UI_PARITY_PIXEL_HEIGHT);

        u32 differing = 0;
        for (u32 y = 0; y < UI_PARITY_PIXEL_HEIGHT; ++y) {
            for (u32 x = 0; x < UI_PARITY_PIXEL_WIDTH; ++x) {
                if (!(runtimePicture.pixel(x, y) == editorPicture.pixel(x, y))) {
                    ++differing;
                }
            }
        }
        CHECK(differing == 0);
    }
}

#endif
