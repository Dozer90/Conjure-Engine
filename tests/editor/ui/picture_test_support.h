#pragma once

#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"

#include "conjure/core/json/document.h"
#include "conjure/core/math.h"
#include "conjure/core/types.h"
#include "conjure/editor/editor_context.h"
#include "conjure/engine/application.h"

#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/renderer/render_scene.h"
    #include "conjure/renderer/renderer.h"
    #include "conjure/rhi/swapchain.h"
#endif

// A fixture for the scene pictures of the Scene and Game panels (docs/design/04_editor.md 3.10, 3.14): the editor's
// headless start has no renderer, and a renderer without a swapchain has no ImGui renderer, so neither shows what
// a windowed editor's panels do. This one is an editor_context over an engine that renders on the null device
// (headless otherwise, no project, the engine's own scene open), plus a second renderer on the same device with a
// null swapchain, which therefore has an ImGui renderer, as a window's renderer has. use_window_renderer() points
// the context at one or the other; end_frame() runs an engine frame and drains the window renderer the way the
// engine drains its own, so its submitted views are drawn once per frame.

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER

namespace editor_test {

    class picture_editor {
        private:
            conjure::testing::log_capture mLog = {};
            std::unique_ptr<conjure::engine::application> mApplication = nullptr;
            std::unique_ptr<conjure::rhi::swapchain> mSwapchain = nullptr;
            std::unique_ptr<conjure::renderer::renderer> mWindowRenderer = nullptr;
            std::unique_ptr<conjure::editor::editor_context> mContext = nullptr;
            conjure::renderer::renderer *mEngineRenderer = nullptr;
            conjure::renderer::render_scene *mLastScene = nullptr;

        public:
            picture_editor();

            /// <summary>
            /// With the project in 'projectDirectory' open (its project.json written before); empty: no project.
            /// </summary>
            explicit picture_editor(const std::filesystem::path &projectDirectory);
            ~picture_editor();

            picture_editor(const picture_editor &) = delete;
            picture_editor &operator=(const picture_editor &) = delete;

        public:
            [[nodiscard]] conjure::editor::editor_context &context() noexcept {
                return *mContext;
            }

            [[nodiscard]] conjure::testing::log_capture &log() noexcept {
                return mLog;
            }

            /// <summary>
            /// The engine's renderer: null device, no swapchain, no ImGui renderer.
            /// </summary>
            [[nodiscard]] conjure::renderer::renderer &engine_renderer() noexcept {
                return *mEngineRenderer;
            }

            /// <summary>
            /// The second renderer: null device, a null swapchain and an ImGui renderer.
            /// </summary>
            [[nodiscard]] conjure::renderer::renderer &window_renderer() noexcept {
                return *mWindowRenderer;
            }

            /// <summary>
            /// Makes editor_context::renderer() the window renderer (true) or the engine's (false, the start).
            /// </summary>
            void use_window_renderer(bool window) noexcept;

            /// <summary>
            /// Runs a command from the UI client and REQUIREs success.
            /// </summary>
            conjure::core::json::document ok(
              std::string_view command,
              conjure::core::json::document args = conjure::core::json::document::object()
            );

            /// <summary>
            /// An entity with a camera component ('camera' is the component's value) at 'position'; its guid.
            /// </summary>
            [[nodiscard]] std::string add_camera(
              std::string_view name,
              conjure::core::json::document camera,
              const conjure::math::vec3 &position
            );

            /// <summary>
            /// One engine frame (step_frame, then the context's tick), then the window renderer's extraction and
            /// render: what was submitted to either renderer since the last end_frame() is drawn once. With
            /// 'tickContext' false the context is not ticked: the test ticked it itself at the start of the frame,
            /// before the panels, where the editor's frame layer ticks it.
            /// </summary>
            void end_frame(bool tickContext = true);

            /// <summary>
            /// The views the window renderer drew in the last end_frame(), in their order; empty before one.
            /// </summary>
            [[nodiscard]] const conjure::renderer::render_scene *last_window_scene() const noexcept {
                return mLastScene;
            }
    };
}

#endif
