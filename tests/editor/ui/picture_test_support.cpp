#include "ui/picture_test_support.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER

#include "conjure/core/log.h"
#include "conjure/editor/editor_command.h"
#include "conjure/editor/command_dispatcher.h"
#include "conjure/editor/play_controller.h"
#include "conjure/engine/engine_config.h"
#include "conjure/engine/project.h"
#include "conjure/rhi/native_window.h"

#include <utility>

using namespace conjure;

namespace editor_test {

    picture_editor::picture_editor() :
        picture_editor(std::filesystem::path()) {}

    picture_editor::picture_editor(const std::filesystem::path &projectDirectory) {
        engine::application_desc desc = {};
        desc.config = engine::engine_config::headless_defaults();
        desc.config.scripting.enabled = false;
        desc.config.rendering.enabled = true;
        desc.config.rendering.backend = engine::rhi_backend_choice::NULL_DEVICE;
        desc.config.rendering.gpuValidation = engine::gpu_validation_level::OFF;
        desc.config.logLevel = core::log_level::WARN;
        if (!projectDirectory.empty()) {
            core::result<engine::project> project = engine::project::load(projectDirectory);
            CONJURE_REQUIRE_OK(project);
            desc.project = std::move(project).value();
        }
        mApplication = std::make_unique<engine::application>(std::move(desc));
        CONJURE_REQUIRE_OK(mApplication->initialise());
        mEngineRenderer = mApplication->context().renderer;
        REQUIRE(mEngineRenderer != nullptr);

        // A window's renderer: the engine's device and shaders, a (null) swapchain, so it has an ImGui renderer.
        renderer::renderer_desc windowDesc = mEngineRenderer->desc();
        rhi::swapchain_desc swapchainDesc = {};
        swapchainDesc.width = 320;
        swapchainDesc.height = 200;
        swapchainDesc.format = rhi::texture_format::RGBA8_UNORM;
        core::result<std::unique_ptr<rhi::swapchain>> swapchain =
          rhi::swapchain::create(*windowDesc.device, rhi::native_window(), swapchainDesc);
        CONJURE_REQUIRE_OK(swapchain);
        mSwapchain = std::move(swapchain).value();
        windowDesc.swapchain = mSwapchain.get();
        windowDesc.enableImGui = true;
        core::result<std::unique_ptr<renderer::renderer>> created = renderer::renderer::create(windowDesc);
        CONJURE_REQUIRE_OK(created);
        mWindowRenderer = std::move(created).value();
        REQUIRE(mWindowRenderer->imgui() != nullptr);

        mContext = std::make_unique<editor::editor_context>(
          *mApplication,
          nullptr,
          editor::editor_display_mode::HEADLESS_OFFSCREEN
        );
        // The engine's own scene, open for the commands that need one.
        mContext->set_scene_state(true, "");
    }

    picture_editor::~picture_editor() {
        // The window's renderer lives on the engine's device, so it goes first. Then as editor_application does it:
        // Play stops while its snapshot's world still exists, the context lets go of what it holds of the engine,
        // among it the scene's assets, and the engine shuts down while the context (whose module consumer the module
        // manager calls) still exists.
        use_window_renderer(false);
        mWindowRenderer.reset();
        mSwapchain.reset();
        if (mContext != nullptr) {
            if (!mContext->play().is_editing()) {
                (void) mContext->play().stop();
            }
            mContext->release_engine_work();
        }
        mApplication->shutdown();
        mContext.reset();
        mApplication.reset();
    }

    void picture_editor::use_window_renderer(bool window) noexcept {
        mApplication->context().renderer = window ? mWindowRenderer.get() : mEngineRenderer;
    }

    core::json::document picture_editor::ok(std::string_view command, core::json::document args) {
        editor::command_request request = {};
        request.name = std::string(command);
        request.args = std::move(args);
        core::result<core::json::document> result = mContext->dispatcher().execute(request);
        REQUIRE_MESSAGE(result.has_value(), command);
        return std::move(result).value();
    }

    std::string picture_editor::add_camera(
      std::string_view name,
      core::json::document camera,
      const math::vec3 &position
    ) {
        const core::json::document made = ok("entity.create", core::json::object({{"name", name}}));
        const std::string guid(made.root()["guid"].as_string());
        (void) ok("component.add", core::json::object({{"entity", guid}, {"type", "camera"}, {"value", camera}}));
        (void) ok(
          "entity.set_transform",
          core::json::object({
            {"entity", guid},
            {"position", core::json::array({position.x, position.y, position.z})},
          })
        );
        return guid;
    }

    void picture_editor::end_frame(bool tickContext) {
        CONJURE_REQUIRE_OK(mApplication->step_frame());
        if (tickContext) {
            mContext->tick();
        }
        renderer::render_scene &scene = mWindowRenderer->begin_extract();
        mWindowRenderer->end_extract();
        mLastScene = &scene;
        CONJURE_REQUIRE_OK(mWindowRenderer->render_frame());
    }
}

#endif
