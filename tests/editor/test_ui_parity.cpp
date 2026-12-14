#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"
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

    #include "conjure/assets/asset_manager.h"
    #include "conjure/assets/asset_source.h"
    #include "conjure/core/log.h"
    #include "conjure/core/result.h"
    #include "conjure/ecs/component_registry.h"
    #include "conjure/ecs/entity.h"
    #include "conjure/ecs/world.h"
    #include "conjure/editor/protocol/protocol_message.h"
    #include "conjure/editor/screenshot_service.h"
    #include "conjure/engine/engine_context.h"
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
    #include "editor/core/scene_view.h"
    #include "engine/engine_services.h"
    #include "engine/subsystems/renderer_components.h"
    #include "engine/subsystems/renderer_subsystem.h"
    #include "engine/subsystems/rhi_subsystem.h"

    #include <imgui.h>

    #include <cmath>
    #include <filesystem>
    #include <format>
    #include <memory>
    #include <optional>
    #include <string>
    #include <string_view>
    #include <utility>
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
// Preview targets join in U4b. No UI producer exists before U1, so each case hands the renderer a hand-built list for
// the target the configuration made.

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
}

#endif
