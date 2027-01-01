#include "editor/core/scene_view.h"
#include "editor/core/scene_view_items.h"

#include "conjure/editor/editor_context.h"

#include "conjure/engine/project.h"

namespace conjure::editor {

    engine::aspect_ratio game_aspect_ratio(const editor_context &context) noexcept {
        const engine::project *project = context.project();
        return project != nullptr ? project->description().window.aspectRatio : engine::aspect_ratio{};
    }
}

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER

#include "conjure/editor/editor_camera.h"
#include "conjure/editor/editor_error.h"
#include "conjure/editor/entity_ref.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/screenshot_service.h"
#include "conjure/editor/user_settings.h"

#include "conjure/core/json/document.h"
#include "conjure/core/string_id.h"
#include "conjure/ecs/component_registry.h"
#include "conjure/ecs/world.h"
#include "conjure/engine/application.h"
#include "conjure/engine/engine_context.h"
#include "conjure/engine/main_camera.h"
#include "conjure/engine/ui_event_router.h"
#include "conjure/renderer/camera.h"
#include "conjure/renderer/components.h"
#include "conjure/renderer/render_target.h"
#include "conjure/renderer/renderer.h"
#include "conjure/rhi/device.h"
#include "conjure/rhi/texture_format.h"
#include "conjure/scene/components.h"
#include "conjure/scene/scene.h"
#include "conjure/ui/draw_data.h"
#include "conjure/ui/handles.h"
#include "conjure/ui/ui_runtime.h"

#include <algorithm>
#include <format>
#include <optional>
#include <string>
#include <utility>

namespace conjure::editor {

    namespace {
        // The camera component's name, hashed at compile time: the Scene view asks for the game camera every frame, and
        // a name hashed at run time is interned, which allocates.
        constexpr core::string_id CAMERA_COMPONENT_ID(renderer::CAMERA_COMPONENT_TYPE_NAME);
        // The camera layer of the rendering settings, hashed at compile time for the same reason.
        constexpr core::string_id POST_PROCESS_COMPONENT_ID(renderer::POST_PROCESS_COMPONENT_TYPE_NAME);

        /// <summary>
        /// The entity's camera component, on or off, or nullptr. The renderer components are named in the ECS by the
        /// engine module, so the editor reaches them by registered id, as the picker does.
        /// </summary>
        const renderer::camera_component *camera_of(
          const ecs::world &world,
          ecs::entity entity,
          ecs::component_id cameraId
        ) {
            if (!cameraId.is_valid() || !world.has_raw(entity, cameraId)) {
                return nullptr;
            }
            return static_cast<const renderer::camera_component *>(world.get_raw(entity, cameraId));
        }

        /// <summary>
        /// The post_process component of a camera's entity (the camera layer of the rendering settings), or nullptr
        /// when it has none that is on or the type is not registered ('id' invalid). Allocates nothing: the game
        /// camera is asked for every frame.
        /// </summary>
        const renderer::post_process_component *camera_overrides(
          const ecs::world &world,
          ecs::entity entity,
          ecs::component_id id
        ) noexcept {
            if (!world.is_component_enabled(entity, id)) {
                return nullptr;
            }
            return static_cast<const renderer::post_process_component *>(world.get_raw(entity, id));
        }

        /// <summary>
        /// A scene camera's view as the engine presents it at run time: renderer::make_camera_view with the camera
        /// entity's post_process component ('overrides', may be null), plus the debug lines the game draws
        /// (renderer_subsystem::extract builds every camera it presents so and adds DRAW_DEBUG).
        /// </summary>
        renderer::render_view scene_camera_view(
          ecs::entity entity,
          const renderer::camera_component &camera,
          const math::mat4 &worldFromCamera,
          renderer::render_target_id target,
          const renderer::post_process_component *overrides
        ) {
            renderer::render_view view = renderer::make_camera_view(camera, worldFromCamera, target, overrides);
            view.exposureCamera = entity.to_u64();
            view.flags |= renderer::view_flags::DRAW_DEBUG;
            return view;
        }

        /// <summary>
        /// view.screenshot through the renderer: a scene_view of the requested size, the view of the requested
        /// camera submitted every frame the request waits, and a read-back once a frame has been drawn into it.
        /// A "game" picture while a game runs in a scene with no camera is the game UI's alone (docs/design/
        /// 19_ui_system.md 13.18), drawn by the renderer's UI-only view at the GAME surface's size: the Game panel's
        /// target when the panel shows the picture, else a target of the backend's own that the GAME surface names
        /// (game_ui_surface::pictureTarget) until the capture. Such a request ends with STALE_STATE when the picture
        /// stops being drawn while it waits, so it never holds the requests behind it.
        /// </summary>
        class renderer_screenshot_backend final : public screenshot_backend {
            private:
                editor_context *mContext = nullptr;
                renderer::renderer *mRenderer = nullptr;
                scene_view mView = {};
                renderer::render_target_id mPanelPicture = {};  // the Game panel's target a game UI capture reads
                u64 mFramesSeen = 0;        // frames_rendered() the last frame_rendered() answered for
                u64 mMissingFrames = 0;    // wait ticks counted by the service without a frame on the target
                u64 mSubmittedFrame = 0;    // renderer::frame_count() when the view was last queued
                bool mGameUi = false;       // the request takes the game UI's picture: no view is queued for it
                bool mSurfaceNamesView = false; // the GAME surface names mView's target
                bool mStale = false;        // the camera or game UI picture went away while the request waited

            public:
                renderer_screenshot_backend(editor_context &context, renderer::renderer &target) noexcept :
                    mContext(&context),
                    mRenderer(&target) {}

                ~renderer_screenshot_backend() override = default;

            public:
                core::result<void> begin(const screenshot_request &request) override {
                    // The service takes one picture at a time, so nothing is in flight here; a target left by
                    // a request that was begun and never captured goes first.
                    release();
                    mFramesSeen = 0;
                    mMissingFrames = 0;
                    mStale = false;
                    if (const conjure::ui::draw_data *paint = game_ui_alone(request); paint != nullptr) {
                        return begin_game_ui(*paint);
                    }
                    // Display-referred, as the runtime's swapchain is, so a game's UI can draw into the picture.
                    CONJURE_TRY(mView.ensure(
                      *mRenderer,
                      math::uvec2(request.width, request.height),
                      rhi::texture_format::RGBA8_UNORM
                    ));
                    // The camera must resolve now, so a request for a camera that does not exist fails when it
                    // is made instead of producing an empty picture.
                    core::result<renderer::render_view> view = screenshot_view(*mContext, request, mView.target());
                    if (!view.has_value()) {
                        mView.release();
                        return view.get_error();
                    }
                    submit_camera(request, view.value());
                    return core::result<void>::success();
                }

                void prepare_frame(const screenshot_request &request) override {
                    // Once per rendered frame: a request made over the protocol is ticked in the frame that
                    // begin() already queued the view for, and a second copy would draw the scene twice. The game
                    // UI's picture needs no view: the GAME context's list draws on it every frame.
                    if (mGameUi || !mView.is_valid() || mSubmittedFrame == mRenderer->frame_count()) {
                        return;
                    }
                    // A camera created during Play can disappear at Stop. Its last frame is no longer current.
                    const core::result<renderer::render_view> view =
                      screenshot_view(*mContext, request, mView.target());
                    if (view.has_value()) {
                        submit_camera(request, view.value());
                    } else {
                        mStale = true;
                    }
                }

                bool frame_rendered(const screenshot_request &request) override {
                    (void) request;
                    if (mGameUi && !follow_game_ui_picture()) {
                        // Nothing draws the picture any more: the request ends now, answered by capture(), instead
                        // of holding every later screenshot behind it until its reply times out.
                        release();
                        mStale = true;
                    }
                    if (mStale) {
                        if (mView.is_valid()) {
                            ++mMissingFrames;
                        }
                        return true;
                    }
                    const u64 rendered = frames_rendered();
                    if (rendered == mFramesSeen) {
                        return false;
                    }
                    mFramesSeen = rendered;
                    return true;
                }

                core::result<core::image> capture(const screenshot_request &request) override {
                    if (mStale) {
                        mStale = false;
                        if (mView.is_valid()) {
                            release();
                            return core::make_error(
                              protocol_error_code::STALE_STATE,
                              std::format(
                                "camera '{}': the camera was removed or switched off while the screenshot waited",
                                request.camera
                              )
                            );
                        }
                        return core::make_error(
                          protocol_error_code::STALE_STATE,
                          "camera \"game\": the game stopped, its game UI stopped painting or the Game panel that "
                          "showed it was hidden while the screenshot waited"
                        );
                    }
                    if (mPanelPicture.is_valid()) {
                        core::result<core::image> image = mRenderer->read_back(mPanelPicture);
                        release();
                        return image;
                    }
                    if (!mView.is_valid()) {
                        return core::make_error(protocol_error_code::INTERNAL, "no render target to read back");
                    }
                    core::result<core::image> image = mRenderer->read_back(mView.target());
                    release();
                    return image;
                }

                void abandon() noexcept override {
                    mView.forget();
                    mPanelPicture = {};
                    mGameUi = false;
                    mSurfaceNamesView = false;
                    mStale = false;
                }

            private:
                void submit_camera(const screenshot_request &request, renderer::render_view view) {
                    mStale = false;
                    // Only the capture frame needs a second UI layout. A missing camera can spend a wait tick
                    // without advancing this target, so include exactly the ticks reported to the service.
                    if (request.gameUi && request.camera != "editor" && request.debugView == "lit"
                        && mView.frames_rendered() + mMissingFrames >= request.waitFrames) {
                        view.flags |= renderer::view_flags::GAME_UI;
                    }
                    mView.submit(view);
                    mSubmittedFrame = mRenderer->frame_count();
                }

                /// <summary>
                /// For a "game" picture while a game runs in a scene with no camera whose game UI paints, the picture
                /// the player sees is the game UI's alone: its paint, which gives the picture's size. nullptr for
                /// every other request.
                /// </summary>
                [[nodiscard]] const conjure::ui::draw_data *game_ui_alone(const screenshot_request &request) {
                    if (!request.gameUi || request.camera != "game" || mContext->play().is_editing() ||
                      !mContext->has_scene()) {
                        return nullptr;
                    }
                    const conjure::ui::draw_data *paint = game_ui_paint();
                    if (paint == nullptr || paint->commands.empty() || paint->viewport.is_empty()
                        || game_camera(*mContext, {}).has_value()) {
                        return nullptr;
                    }
                    return paint;
                }

                [[nodiscard]] const conjure::ui::draw_data *game_ui_paint() const noexcept {
                    const conjure::ui::ui_runtime *runtime = mContext->engine_context().ui;
                    return runtime != nullptr ? runtime->draw_data_of(conjure::ui::GAME_CONTEXT) : nullptr;
                }

                /// <summary>
                /// A Game panel that shows the picture holds it already. Without one (a headless or off-screen
                /// editor) the GAME surface is the window's, and a target of that size takes the game UI until the
                /// capture. A hidden or closed panel leaves the game UI no picture.
                /// </summary>
                core::result<void> begin_game_ui(const conjure::ui::draw_data &paint) {
                    engine::application &app = mContext->engine();
                    engine::game_ui_surface surface = app.current_game_ui_surface();
                    if (surface.mode == engine::game_ui_surface_mode::PICTURE) {
                        const renderer::render_target_id picture =
                          renderer::render_target_id::from_u64(surface.pictureTarget);
                        const renderer::render_target *target = mRenderer->get_render_target(picture);
                        if (target == nullptr) {
                            return core::make_error(
                              protocol_error_code::NOT_AVAILABLE,
                              "camera \"game\": the scene has no enabled camera and the Game panel has no picture yet"
                            );
                        }
                        mPanelPicture = picture;
                        mFramesSeen = target->frames_rendered();
                        mGameUi = true;
                        return core::result<void>::success();
                    }
                    if (surface.mode != engine::game_ui_surface_mode::WINDOW) {
                        return core::make_error(
                          protocol_error_code::NOT_AVAILABLE,
                          "camera \"game\": the scene has no enabled camera and the Game panel that shows the game UI "
                          "is hidden"
                        );
                    }
                    const math::urect viewport = paint.viewport;
                    CONJURE_TRY(mView.ensure(
                      *mRenderer,
                      math::uvec2(viewport.right(), viewport.bottom()),
                      rhi::texture_format::RGBA8_UNORM
                    ));
                    surface.pictureTarget = mView.target().to_u64();
                    app.set_game_ui_surface(surface);
                    mSurfaceNamesView = true;
                    mGameUi = true;
                    return core::result<void>::success();
                }

                /// <summary>
                /// While a game UI request waits: true while its picture still takes the game UI. The Game panel's
                /// picture is followed to the target the panel hands over now (a resize or a target made again
                /// names another one, whose next frame is then waited for). False once the game stopped, its game
                /// UI paints nothing or the GAME surface no longer names the picture (the panel was hidden or
                /// closed).
                /// </summary>
                [[nodiscard]] bool follow_game_ui_picture() {
                    if (mContext->play().is_editing()) {
                        return false;
                    }
                    const conjure::ui::draw_data *paint = game_ui_paint();
                    if (paint == nullptr || paint->commands.empty()) {
                        return false;
                    }
                    const engine::game_ui_surface surface = mContext->engine().current_game_ui_surface();
                    if (mSurfaceNamesView) {
                        return surface.pictureTarget == mView.target().to_u64();
                    }
                    if (surface.mode != engine::game_ui_surface_mode::PICTURE || surface.pictureTarget == 0) {
                        return false;
                    }
                    const renderer::render_target_id picture =
                      renderer::render_target_id::from_u64(surface.pictureTarget);
                    if (picture != mPanelPicture) {
                        const renderer::render_target *target = mRenderer->get_render_target(picture);
                        mPanelPicture = picture;
                        mFramesSeen = target != nullptr ? target->frames_rendered() : 0;
                    }
                    return true;
                }

                [[nodiscard]] u64 frames_rendered() const noexcept {
                    if (!mPanelPicture.is_valid()) {
                        return mView.frames_rendered();
                    }
                    const renderer::render_target *target = mRenderer->get_render_target(mPanelPicture);
                    return target != nullptr ? target->frames_rendered() : 0;
                }

                /// <summary>
                /// Lets go of the request's picture: the GAME surface no longer names a target of the backend's, and
                /// that target is destroyed.
                /// </summary>
                void release() noexcept override {
                    if (mSurfaceNamesView) {
                        engine::application &app = mContext->engine();
                        engine::game_ui_surface surface = app.current_game_ui_surface();
                        if (surface.pictureTarget == mView.target().to_u64()) {
                            surface.pictureTarget = 0;
                            app.set_game_ui_surface(surface);
                        }
                    }
                    mView.release();
                    mPanelPicture = {};
                    mGameUi = false;
                    mSurfaceNamesView = false;
                }
        };
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Views

    renderer::render_view make_editor_camera_view(
      const editor_camera &camera,
      renderer::render_target_id target,
      bool postProcess
    ) {
        renderer::render_view view = {};
        view.cameraData.projection = camera.is_orthographic()
          ? renderer::projection_type::ORTHOGRAPHIC
          : renderer::projection_type::PERSPECTIVE;
        view.cameraData.verticalFovRadians = camera.vertical_fov();
        view.cameraData.orthographicHeight = camera.orthographic_height();
        view.cameraData.nearPlane = camera.near_plane();
        view.cameraData.farPlane = camera.far_plane();
        view.viewFromWorld = camera.view_matrix();
        view.cameraPosition = camera.position();
        view.target = target;
        // The game's own debug lines show in the editor's picture of the scene, as in a scene camera's. The editor's
        // overlays (grid, bounds, colliders) are not among them: the Scene panel paints those over its picture with the
        // kit (04b 3.16.12, code sweep F519), so no camera view of the game ever draws them.
        // ISOLATED_SHADOWS (code sweep W3-SA-L3): the editor camera's local-light shadows come from the casters on its
        // own layers (all of them), and its view stays out of the caster union the scene cameras' views share. So the
        // Game panel and the "game" and entity view.screenshot captures, which stay shared as the runtime's views are,
        // get no shadows of casters on layers only the editor camera renders. They show what the runtime shows for
        // that camera when it is the only camera presented: the runtime's shared union holds every camera it
        // presents, the editor's only the scene-camera views it submits (the Game panel's and a queued capture's).
        // The Scene panel's view and the "editor" screenshot camera have the same mask, so they share one atlas key.
        // The renderer renders the atlas again at each change of key along the view order (a queued view.screenshot
        // view, then the Scene panel's, then the Game panel's): a frame in which the union of the scene-camera views'
        // masks (the Game panel's and a queued "game" or entity capture's) leaves out a layer holding casters renders
        // it twice, and three times when such a capture is queued.
        view.flags = renderer::view_flags::DRAW_DEBUG | renderer::view_flags::ISOLATED_SHADOWS;
        if (!postProcess) {
            view.flags |= renderer::view_flags::NO_POST_PROCESS;
        }
        view.background = SCENE_VIEW_BACKGROUND;
        return view;
    }

    void apply_debug_view(renderer::render_view &view, editor_context::shading_mode mode) noexcept {
        if (mode != editor_context::shading_mode::AMBIENT_OCCLUSION) {
            return;
        }
        view.debugMode = renderer::view_debug_mode::AMBIENT_OCCLUSION;
        view.flags |= renderer::view_flags::SKIP_SHADOWS;
    }

    core::result<resolved_camera> resolve_camera(
      editor_context &context,
      std::string_view camera,
      renderer::render_target_id target
    ) {
        if (camera == "editor") {
            fit_editor_view(context);
            const bool twoD = context.current_view_mode() == editor_context::view_mode::TWO_D;
            return resolved_camera{make_editor_camera_view(context.camera(), target, !twoD), {}};
        }
        if (!context.has_scene()) {
            return core::make_error(protocol_error_code::SCENE_NOT_OPEN, "no scene is open");
        }
        if (camera == "game") {
            const std::optional<resolved_camera> chosen = game_camera(context, target);
            if (!chosen.has_value()) {
                return core::make_error(
                  protocol_error_code::COMPONENT_NOT_FOUND,
                  "camera \"game\": the scene has no enabled camera"
                );
            }
            return *chosen;
        }
        ecs::world &world = context.world();
        const ecs::component_id cameraId = context.components().find(CAMERA_COMPONENT_ID);
        const core::json::document reference = core::json::object({{"camera", camera}});
        CONJURE_TRY_ASSIGN(
          const ecs::entity entity,
          entity_ref::resolve(reference.root()["camera"], context.scene())
        );
        const renderer::camera_component *component = camera_of(world, entity, cameraId);
        const scene::render_world_transform *transform = world.get<const scene::render_world_transform>(entity);
        if (component == nullptr || transform == nullptr) {
            return core::make_error(
              protocol_error_code::COMPONENT_NOT_FOUND,
              std::format("camera '{}': the entity has no camera component", camera)
            );
        }
        const ecs::component_id overridesId = context.components().find(POST_PROCESS_COMPONENT_ID);
        const renderer::post_process_component *overrides = camera_overrides(world, entity, overridesId);
        return resolved_camera{scene_camera_view(entity, *component, transform->matrix, target, overrides), entity};
    }

    std::optional<resolved_camera> game_camera(editor_context &context, renderer::render_target_id target) {
        if (!context.has_scene()) {
            return std::nullopt;
        }
        // The main-camera rule is the engine's, so the Game panel shows the camera the shipped game shows first.
        ecs::world &world = context.world();
        u32 examined = 0;
        const ecs::entity chosen = engine::find_main_camera(world, examined);
        if (chosen.is_null()) {
            return std::nullopt;
        }
        const renderer::camera_component *camera =
          camera_of(world, chosen, context.components().find(CAMERA_COMPONENT_ID));
        // Read as const: a non-const get would stamp the transform's column as written every frame.
        const scene::render_world_transform *transform = world.get<const scene::render_world_transform>(chosen);
        if (camera == nullptr || transform == nullptr) {
            return std::nullopt;
        }
        const renderer::post_process_component *overrides =
          camera_overrides(world, chosen, context.components().find(POST_PROCESS_COMPONENT_ID));
        return resolved_camera{
          scene_camera_view(chosen, *camera, transform->matrix, target, overrides), chosen, examined
        };
    }

    core::result<renderer::render_view> resolve_camera_view(
      editor_context &context,
      std::string_view camera,
      renderer::render_target_id target
    ) {
        CONJURE_TRY_ASSIGN(const resolved_camera chosen, resolve_camera(context, camera, target));
        return chosen.view;
    }

    std::optional<resolved_camera> scene_exposure_camera(
      editor_context &context,
      renderer::render_target_id target,
      editor_context::shading_mode mode
    ) {
        if (context.current_view_mode() == editor_context::view_mode::TWO_D ||
          mode != editor_context::shading_mode::LIT || !context.user_settings().matchGameExposure) {
            return std::nullopt;
        }
        return game_camera(context, target);
    }

    renderer::render_view scene_panel_view(
      editor_context &context,
      renderer::render_target_id target,
      editor_context::shading_mode mode
    ) {
        const bool twoD = context.current_view_mode() == editor_context::view_mode::TWO_D;
        auto view = make_editor_camera_view(context.camera(), target, !twoD);
        apply_debug_view(view, mode);
        // Local volume weights depend on the two poses at extraction, even without a camera override.
        const auto game = scene_exposure_camera(context, target, mode);
        constexpr auto POST = renderer::view_settings_override_flags::POST_PROCESS;
        if (!game) {
            return view;
        }
        if (has_flag(game->view.flags, renderer::view_flags::NO_POST_PROCESS)) {
            // The game shows its colours without exposure and tonemapping, and nothing but the same matches it.
            view.flags |= renderer::view_flags::NO_POST_PROCESS;
            return view;
        }
        view.matchGameExposure = true;
        if (!has_flag(game->view.settingsOverride, POST)) {
            return view;
        }
        const auto *defaults = context.engine_context().renderDefaults;
        if (defaults == nullptr) {
            return view;
        }
        // The renderer overrides a whole group at a time. Start with the editor's resolved group so
        // selecting the game's exposure cannot change bloom, tonemapping or the white point.
        const auto base = support::scene_post_process(context, defaults->get());
        auto matched = base;
        renderer::match_exposure(matched, game->view.postProcess);
        if (matched != base) {
            view.postProcess = matched;
            view.settingsOverride |= POST;
        }
        return view;
    }

    core::result<renderer::render_view> screenshot_view(
      editor_context &context,
      const screenshot_request &request,
      renderer::render_target_id target
    ) {
        const editor_context::shading_mode mode =
          parse_shading_mode(request.debugView).value_or(editor_context::shading_mode::LIT);
        if (request.camera == "editor") {
            fit_editor_view(context);
            return scene_panel_view(context, target, mode);
        }
        CONJURE_TRY_ASSIGN(resolved_camera chosen, resolve_camera(context, request.camera, target));
        renderer::render_view &view = chosen.view;
        view.poseCamera = chosen.entity.to_u64();
        apply_debug_view(view, mode);
        if (request.camera == "game") {
            const math::uvec2 size(request.width, request.height);
            const math::urect place = engine::framed_picture(size, game_aspect_ratio(context));
            if (math::uvec2(place.width, place.height) != size) {
                view.viewport = place;
                view.flags |= renderer::view_flags::CLEAR_TARGET;
            }
        }
        return view;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // scene_view

    scene_view::scene_view() = default;

    scene_view::~scene_view() {
        release();
    }

    core::result<void> scene_view::ensure(
      renderer::renderer &renderer,
      math::uvec2 size,
      rhi::texture_format colourFormat
    ) {
        const u32 limit = std::max<u32>(renderer.device().capabilities().maxTextureDimension2d, 1);
        const math::uvec2 clamped(std::clamp<u32>(size.x, 1, limit), std::clamp<u32>(size.y, 1, limit));
        if (mRenderer != &renderer) {
            // Another renderer means the engine restarted: the old target died with the old renderer.
            mRenderer = &renderer;
            mTarget = {};
            mSize = math::uvec2(0, 0);
        }
        if (mTarget.is_valid() && renderer.get_render_target(mTarget) == nullptr) {
            mTarget = {};
        }
        if (mTarget.is_valid() && mColourFormat != colourFormat) {
            // A resize keeps the format; another one needs a new target.
            release();
        }
        if (!mTarget.is_valid()) {
            renderer::render_target_desc desc = {};
            desc.size = clamped;
            desc.colourFormat = colourFormat;
            desc.withDepth = true;
            core::result<renderer::render_target_id> created = renderer.create_render_target(desc);
            if (!created.has_value()) {
                mSize = math::uvec2(0, 0);
                return created.get_error();
            }
            mTarget = created.value();
            mSize = clamped;
            mColourFormat = colourFormat;
            return core::result<void>::success();
        }
        if (mSize == clamped) {
            return core::result<void>::success();
        }
        const core::result<void> resized = renderer.resize_render_target(mTarget, clamped);
        if (!resized.has_value()) {
            release();
            return resized;
        }
        mSize = clamped;
        return core::result<void>::success();
    }

    void scene_view::release() noexcept {
        if (mRenderer != nullptr && mTarget.is_valid()) {
            mRenderer->destroy_render_target(mTarget);
        }
        mTarget = {};
        mSize = math::uvec2(0, 0);
    }

    void scene_view::forget() noexcept {
        mRenderer = nullptr;
        mTarget = {};
        mSize = math::uvec2(0, 0);
    }

    void scene_view::submit(renderer::render_view view) {
        if (mRenderer == nullptr || !mTarget.is_valid()) {
            return;
        }
        view.target = mTarget;
        mRenderer->submit_view(view);
    }

    renderer::gpu_texture_id scene_view::colour_texture() const noexcept {
        if (mRenderer == nullptr || !mTarget.is_valid()) {
            return {};
        }
        const renderer::render_target *target = mRenderer->get_render_target(mTarget);
        return target != nullptr ? target->colour_texture() : renderer::gpu_texture_id{};
    }

    u64 scene_view::frames_rendered() const noexcept {
        if (mRenderer == nullptr || !mTarget.is_valid()) {
            return 0;
        }
        const renderer::render_target *target = mRenderer->get_render_target(mTarget);
        return target != nullptr ? target->frames_rendered() : 0;
    }

    /*===========================================================================*/
    /*===========================================================================*/
    // Screenshot backend

    std::unique_ptr<screenshot_backend> make_renderer_screenshot_backend(
      editor_context &context,
      renderer::renderer &target
    ) {
        return std::make_unique<renderer_screenshot_backend>(context, target);
    }
}

#endif
