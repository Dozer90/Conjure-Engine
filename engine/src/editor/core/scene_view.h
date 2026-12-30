#pragma once

#include "conjure/core/image.h"
#include "conjure/core/math.h"
#include "conjure/core/result.h"
#include "conjure/core/types.h"
#include "conjure/ecs/entity.h"
#include "conjure/engine/aspect_ratio.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/editor/editor_context.h"
    #include "conjure/renderer/gpu_ids.h"
    #include "conjure/renderer/render_scene.h"
    #include "conjure/renderer/render_settings.h"
    #include "conjure/rhi/texture_format.h"
#endif

#include <memory>
#include <optional>
#include <string_view>

// Scene views (docs/design/04_editor.md 3.8, 3.10; code sweep F104): the editor's own pictures of the scene,
// drawn into an off-screen render target instead of the swapchain. The Scene panel shows one through the
// editor camera, the Game panel one through the game camera, view.screenshot captures one through the camera it
// names. Every frame the owner submits one
// renderer::render_view; the renderer draws it with the scene's own views and before the ImGui pass, so a
// panel shows the picture in the frame it was drawn. The Game panel's and a screenshot's targets are RGBA8_UNORM,
// display-referred as the runtime's swapchain is, so a game's UI could draw into them; the Scene panel's keeps
// RGBA8_SRGB (docs/design/19_ui_system.md 13.3).
//
// Private to the editor libraries: the renderer is a private dependency of both, so none of this may appear
// in a public editor header. Without the renderer compiled in the header declares an empty scene_view, which
// keeps the owners' members and destructors identical in both builds.

namespace conjure::renderer {
    class renderer;
}

namespace conjure::editor {

    class editor_camera;
    class editor_context;
    class screenshot_backend;
    struct screenshot_request;

    /// <summary>
    /// The aspect ratio of the edited project's game (project.json "window.aspect_ratio"), as the project has it now;
    /// one that fills without a project. The Game panel, the camera frame and "game" screenshots frame their picture to
    /// it.
    /// </summary>
    [[nodiscard]] engine::aspect_ratio game_aspect_ratio(const editor_context &context) noexcept;

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER

    /// <summary>
    /// The grey an "editor" camera screenshot shows where the scene draws nothing and has no sky:
    /// render_view::background, sRGB-encoded. Game views keep black. The Scene panel's own picture keeps the coverage
    /// as alpha instead (renderer::view_flags::KEEP_COVERAGE_ALPHA) and shows the theme's viewport backdrop and the
    /// grid there (docs/design/04_editor.md 3.15).
    /// </summary>
    inline constexpr core::rgba8 SCENE_VIEW_BACKGROUND = {30, 31, 36, 255};

    /// <summary>
    /// The view that shows the scene through the editor camera into 'target': the camera's view matrix and a
    /// projection that equals editor_camera::projection_matrix for the target's aspect, so picking
    /// (editor_camera::screen_ray) and the gizmos, which use the camera's own matrices, agree with the picture.
    /// 'postProcess' false keeps authored colours (the 2D view mode). The background is SCENE_VIEW_BACKGROUND.
    /// The view carries renderer::view_flags::ISOLATED_SHADOWS, so its local-light shadow casters are its own layers'
    /// and it adds nothing to the caster union the scene cameras' views share.
    /// </summary>
    [[nodiscard]] renderer::render_view make_editor_camera_view(
      const editor_camera &camera,
      renderer::render_target_id target,
      bool postProcess
    );

    /// <summary>
    /// Applies a shading mode to a view: AMBIENT_OCCLUSION sets debugMode AMBIENT_OCCLUSION and adds SKIP_SHADOWS, so
    /// the view states what it gets (the renderer draws a view in a debug mode without shadows and leaves it out of
    /// the shadow casters whatever its flags say); LIT leaves the view as it was.
    /// </summary>
    void apply_debug_view(renderer::render_view &view, editor_context::shading_mode mode) noexcept;

    namespace support {
        // Read the same project and scene layers as render.resolved_settings, before any camera overrides.
        [[nodiscard]] renderer::post_process_settings scene_post_process(
          editor_context &context,
          const renderer::render_settings &defaults
        );
    }

    /// <summary>
    /// The Scene panel and an editor capture share this view. In Lit 3D it can borrow the game camera's
    /// exposure without borrowing the rest of its post-processing or its layer mask.
    /// </summary>
    [[nodiscard]] renderer::render_view scene_panel_view(
      editor_context &context,
      renderer::render_target_id target,
      editor_context::shading_mode mode
    );

    /// <summary>
    /// A camera resolve_camera chose: its view, and the entity carrying it (the null entity for "editor").
    /// </summary>
    struct resolved_camera {
        renderer::render_view view = {};
        ecs::entity entity = {};
        u32 examined = 0;       // "game": the candidates engine::find_main_camera visited, the enabled entities
                                // carrying a camera and a render world transform alone (the budget of a Scene view
                                // that asks every frame); 0 for "editor" and a guid
    };

    /// <summary>
    /// The camera a screenshot's camera names, its view into 'target': "editor" is the editor camera (as the Scene
    /// panel shows it), "game" the scene camera engine::find_main_camera names, the one the engine shows first (an
    /// enabled camera: a main one before any other, then the highest priority, then world order; what the Game panel
    /// shows) and anything else the guid of an entity with a camera. A scene camera's view is the one the runtime
    /// presents: the camera's own settings, the groups its entity's post_process component overrides
    /// (renderer::make_camera_view) and the debug lines the game draws (DRAW_DEBUG), its local-light shadows shared
    /// with the other scene-camera views the editor submits, as the runtime shares them among the cameras it presents.
    /// The editor camera's base view carries no override and isolates its local-light shadows (ISOLATED_SHADOWS).
    /// scene_panel_view applies the user's exposure choice once the shading mode is known.
    /// SCENE_NOT_OPEN without a scene, COMPONENT_NOT_FOUND when "game" finds no camera or the entity has none,
    /// ENTITY_NOT_FOUND for a guid that names no live entity.
    /// </summary>
    [[nodiscard]] core::result<resolved_camera> resolve_camera(
      editor_context &context,
      std::string_view camera,
      renderer::render_target_id target
    );

    /// <summary>
    /// resolve_camera's "game": the camera engine::find_main_camera names in the scene's world, with the count of
    /// candidates it visited (resolved_camera::examined); nullopt without a scene or an enabled camera. Nothing is
    /// allocated on the way, so the Scene view asks for it every frame (its camera frame).
    /// </summary>
    [[nodiscard]] std::optional<resolved_camera> game_camera(
      editor_context &context,
      renderer::render_target_id target
    );

    /// <summary>The game camera whose exposure the lit 3D Scene follows, if matching is active.</summary>
    [[nodiscard]] std::optional<resolved_camera> scene_exposure_camera(
      editor_context &context,
      renderer::render_target_id target,
      editor_context::shading_mode mode
    );

    /// <summary>
    /// resolve_camera's view alone.
    /// </summary>
    [[nodiscard]] core::result<renderer::render_view> resolve_camera_view(
      editor_context &context,
      std::string_view camera,
      renderer::render_target_id target
    );

    /// <summary>
    /// An "editor" capture uses scene_panel_view, including the exposure preference. Other cameras use
    /// resolve_camera with debugView applied and the pose sampled again at extraction. An unknown debugView
    /// counts as "lit". A "game" view lies in the request's size as the project's aspect ratio frames
    /// it, between black bars. The renderer screenshot backend builds every view it submits with this
    /// function. Errors as for resolve_camera_view.
    /// </summary>
    [[nodiscard]] core::result<renderer::render_view> screenshot_view(
      editor_context &context,
      const screenshot_request &request,
      renderer::render_target_id target
    );

    /// <summary>
    /// A render target and the view drawn into it. The target belongs to one renderer; ensure() with another
    /// one (the engine was restarted) forgets the old target instead of destroying it through a dead renderer.
    /// The owner must destroy or release() the view while that renderer is alive.
    /// </summary>
    class scene_view {
        private:
            renderer::renderer *mRenderer = nullptr;
            renderer::render_target_id mTarget = {};
            math::uvec2 mSize = math::uvec2(0, 0);
            rhi::texture_format mColourFormat = rhi::texture_format::RGBA8_SRGB;   // the target's, while it exists

        public:
            scene_view();
            ~scene_view();

            scene_view(const scene_view &) = delete;
            scene_view &operator=(const scene_view &) = delete;

        public:
            /// <summary>
            /// Makes the target exist at 'size' pixels (each side clamped to 1..the device's texture limit) with
            /// 'colourFormat' colour (renderer::render_target_desc::colourFormat): created on first use, resized
            /// when the size differs, which waits for the GPU, and made again when the format differs. The target id
            /// and its colour texture id survive a resize, not a new format. RGBA8_SRGB, the default, suits a
            /// picture that only shows the scene; RGBA8_UNORM is display-referred, the format of the runtime's
            /// swapchain, for a picture of what the game shows (docs/design/19_ui_system.md 13.3). After a failure
            /// the view has no target.
            /// </summary>
            [[nodiscard]] core::result<void> ensure(
              renderer::renderer &renderer,
              math::uvec2 size,
              rhi::texture_format colourFormat = rhi::texture_format::RGBA8_SRGB
            );

            /// <summary>
            /// Destroys the target; the view can be used again with ensure().
            /// </summary>
            void release() noexcept;

            /// <summary>
            /// Drops the target without destroying it, for an owner that cannot tell whether the renderer
            /// is still alive (the engine is restarting or shutting down): a renderer destroys every target
            /// it still holds when it goes.
            /// </summary>
            void forget() noexcept;

            /// <summary>
            /// Queues 'view' for the frame being built, with this view's target in place of its own. Nothing
            /// happens without a target.
            /// </summary>
            void submit(renderer::render_view view);

            [[nodiscard]] bool is_valid() const noexcept {
                return mTarget.is_valid();
            }

            [[nodiscard]] renderer::render_target_id target() const noexcept {
                return mTarget;
            }

            [[nodiscard]] math::uvec2 size() const noexcept {
                return mSize;
            }

            /// <summary>
            /// The renderer the target lives in; nullptr without a target.
            /// </summary>
            [[nodiscard]] renderer::renderer *owner() const noexcept {
                return mRenderer;
            }

            /// <summary>
            /// The target's colour texture (for imgui_renderer::register_texture); invalid without a target.
            /// </summary>
            [[nodiscard]] renderer::gpu_texture_id colour_texture() const noexcept;

            /// <summary>
            /// Frames rendered into the target since it was created or last resized; 0 without a target.
            /// </summary>
            [[nodiscard]] u64 frames_rendered() const noexcept;
    };

    /// <summary>
    /// The screenshot backend over a renderer: an RGBA8_UNORM scene_view of the requested size, the format of the
    /// runtime's swapchain, through the requested camera in the requested shading (screenshot_view), read back with
    /// renderer::read_back (sRGB-encoded bytes).
    /// screenshot_service::create_renderer_backend returns it on a real device only; the null device reads back
    /// zeros, which is of use to tests and to nobody else.
    /// </summary>
    [[nodiscard]] std::unique_ptr<screenshot_backend> make_renderer_screenshot_backend(
      editor_context &context,
      renderer::renderer &target
    );

#else

    class scene_view {};

#endif
}
