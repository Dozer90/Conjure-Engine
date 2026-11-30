#include "conjure/testing/doctest.h"

#include "editor_test_support.h"

#include "conjure/testing/allocation_scope.h"
#include "conjure/testing/approx.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"

#include "conjure/core/json/document.h"
#include "conjure/core/log.h"
#include "conjure/core/math.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"
#include "conjure/editor/editor_camera.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/protocol/protocol_message.h"
#include "conjure/editor/screenshot_service.h"
#include "conjure/engine/application.h"
#include "conjure/engine/engine_config.h"
#include "editor/core/scene_view.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "conjure/testing/test_environment.h"
    #include "renderer_test_support.h"

    #include "conjure/core/image.h"
    #include "conjure/renderer/camera.h"
    #include "conjure/renderer/render_scene.h"
    #include "conjure/renderer/render_target.h"
    #include "conjure/renderer/renderer.h"
#endif

#include <filesystem>
#include <optional>
#include <string>
#include <utility>

// editor/core/scene_view.h (docs/design/04_editor.md 3.8, 3.10; code sweep F104): the editor's own pictures of
// the scene. The view built from the editor camera must be the camera picking and the gizmos use, a
// screenshot's camera name must resolve to the view the engine would draw, and a scene_view must own its render
// target through resizes, releases and an engine that went away. Everything runs on the null device: what the
// pixels look like is the renderer's [gpu] cases' business, except the one [gpu] case here that takes a
// view.screenshot through the backend on WARP and reads the written PNG (real-window RW2).

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::testing;

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER

namespace {
    /// <summary>
    /// A headless engine with the renderer on the null device (the editor's own headless start has none).
    /// </summary>
    [[nodiscard]] engine::application_desc null_rendering_desc() {
        engine::application_desc desc = {};
        desc.config = engine::engine_config::headless_defaults();
        desc.config.scripting.enabled = false;
        desc.config.rendering.enabled = true;
        desc.config.rendering.backend = engine::rhi_backend_choice::NULL_DEVICE;
        desc.config.rendering.gpuValidation = engine::gpu_validation_level::OFF;
        desc.config.logLevel = core::log_level::WARN;
        return desc;
    }

    [[nodiscard]] std::string add_camera(
      editor_test::headless_editor &editor,
      std::string_view name,
      core::json::document camera,
      const math::vec3 &position
    ) {
        const std::string guid = editor.create_entity(name);
        (void) editor.ok(
          "component.add",
          core::json::object({{"entity", guid}, {"type", "camera"}, {"value", std::move(camera)}})
        );
        (void) editor.ok(
          "entity.set_transform",
          core::json::object({
            {"entity", guid},
            {"position", core::json::array({position.x, position.y, position.z})},
          })
        );
        return guid;
    }
}

TEST_SUITE("editor/scene_view") {

    TEST_CASE("make_editor_camera_view - the view is the editor camera that picking and the gizmos use") {
        editor_camera camera = {};
        camera.set_look_at(math::vec3(6.0f, 4.0f, 8.0f), math::vec3(1.0f, 0.5f, 0.0f));
        camera.set_vertical_fov(0.9f);
        camera.set_planes(0.25f, 500.0f);
        const renderer::render_target_id target = renderer::render_target_id::from_u64(0x0000000200000003ull);

        const renderer::render_view perspective = make_editor_camera_view(camera, target, true);
        CHECK(perspective.target == target);
        CONJURE_CHECK_APPROX(perspective.viewFromWorld, camera.view_matrix());
        CONJURE_CHECK_APPROX(perspective.cameraPosition, camera.position());
        CHECK(perspective.cameraData.projection == renderer::projection_type::PERSPECTIVE);
        CHECK(has_flag(perspective.flags, renderer::view_flags::DRAW_DEBUG));
        CHECK_FALSE(has_flag(perspective.flags, renderer::view_flags::NO_POST_PROCESS));
        CHECK(perspective.layerMask == 0xFFFFFFFFu);
        // The renderer builds its projection from cameraData and the target's aspect; it must be the matrix
        // editor_camera::screen_ray unprojects with, or a click would not hit what the picture shows.
        for (const f32 aspect : {1.0f, 16.0f / 9.0f, 0.5f}) {
            CAPTURE(aspect);
            CONJURE_CHECK_APPROX(
              renderer::clip_from_view(perspective.cameraData, aspect),
              camera.projection_matrix(aspect)
            );
        }

        camera.set_orthographic(true);
        camera.set_orthographic_height(12.0f);
        const renderer::render_view orthographic = make_editor_camera_view(camera, target, false);
        CHECK(orthographic.cameraData.projection == renderer::projection_type::ORTHOGRAPHIC);
        CHECK(has_flag(orthographic.flags, renderer::view_flags::NO_POST_PROCESS));
        CONJURE_CHECK_APPROX(
          renderer::clip_from_view(orthographic.cameraData, 1.5f),
          camera.projection_matrix(1.5f)
        );
    }

    TEST_CASE("regression - real-window RW2: the Scene view asks for the panel grey, a scene camera keeps black") {
        // The Scene view's picture became opaque, which hid the grey the panel drew behind it; the grey is now the
        // view's background, so empty space in an "editor" screenshot stays grey while a game view stays black. The
        // Scene panel adds KEEP_COVERAGE_ALPHA to its own view (its themed backdrop and grid show there); the view
        // made here, which screenshots take, never has it.
        CHECK(SCENE_VIEW_BACKGROUND == core::rgba8{30, 31, 36, 255});
        editor_test::headless_editor editor = {};
        editor_context &context = editor.context();
        const renderer::render_target_id target = renderer::render_target_id::from_u64(0x0000000100000001ull);
        for (const bool twoD : {false, true}) {
            CAPTURE(twoD);
            (void) editor.ok("view.set_mode", core::json::object({{"mode", twoD ? "2d" : "3d"}}));
            CHECK(make_editor_camera_view(context.camera(), target, !twoD).background == SCENE_VIEW_BACKGROUND);
            const core::result<renderer::render_view> shot = resolve_camera_view(context, "editor", target);
            CONJURE_REQUIRE_OK(shot);
            CHECK(shot.value().background == SCENE_VIEW_BACKGROUND);
            CHECK_FALSE(has_flag(shot.value().flags, renderer::view_flags::KEEP_COVERAGE_ALPHA));
        }
        const std::string camera = add_camera(
          editor,
          "Main",
          core::json::object({{"isMain", true}}),
          math::vec3(0.0f, 0.0f, 4.0f)
        );
        editor.pump(2);
        const core::result<renderer::render_view> game = resolve_camera_view(context, "game", target);
        CONJURE_REQUIRE_OK(game);
        CHECK(game.value().background == core::rgba8{});
        const core::result<renderer::render_view> named = resolve_camera_view(context, camera, target);
        CONJURE_REQUIRE_OK(named);
        CHECK(named.value().background == core::rgba8{});
    }

    TEST_CASE("resolve_camera_view - editor, game and an entity name the view the engine would draw") {
        editor_test::headless_editor editor = {};
        editor_context &context = editor.context();
        const renderer::render_target_id target = renderer::render_target_id::from_u64(0x0000000100000001ull);

        // "editor" needs no scene camera and follows the view mode: 2D keeps authored colours.
        (void) editor.ok(
          "view.set_camera",
          core::json::object({
            {"position", core::json::array({0.0f, 0.0f, 10.0f})},
            {"target", core::json::array({0.0f, 0.0f, 0.0f})},
          })
        );
        const core::result<renderer::render_view> editorView = resolve_camera_view(context, "editor", target);
        CONJURE_REQUIRE_OK(editorView);
        CHECK(editorView.value().target == target);
        CONJURE_CHECK_APPROX(editorView.value().cameraPosition, math::vec3(0.0f, 0.0f, 10.0f));
        CHECK_FALSE(has_flag(editorView.value().flags, renderer::view_flags::NO_POST_PROCESS));
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
        const core::result<renderer::render_view> flatView = resolve_camera_view(context, "editor", target);
        CONJURE_REQUIRE_OK(flatView);
        CHECK(has_flag(flatView.value().flags, renderer::view_flags::NO_POST_PROCESS));
        CHECK(flatView.value().cameraData.projection == renderer::projection_type::ORTHOGRAPHIC);

        // No camera in the scene yet.
        CONJURE_CHECK_ERROR(resolve_camera_view(context, "game", target), protocol_error_code::COMPONENT_NOT_FOUND);

        // "game" is the camera the engine shows first: main cameras before the others, then by priority.
        const std::string side = add_camera(
          editor,
          "Side",
          core::json::object({{"isMain", false}, {"priority", 9}}),
          math::vec3(-7.0f, 0.0f, 0.0f)
        );
        editor.pump(2);
        core::result<renderer::render_view> game = resolve_camera_view(context, "game", target);
        CONJURE_REQUIRE_OK(game);
        CONJURE_CHECK_APPROX(game.value().cameraPosition, math::vec3(-7.0f, 0.0f, 0.0f));
        const std::string low = add_camera(
          editor,
          "MainLow",
          core::json::object({{"priority", 1}, {"postProcess", false}}),
          math::vec3(0.0f, 3.0f, 0.0f)
        );
        const std::string high = add_camera(
          editor,
          "MainHigh",
          core::json::object({{"priority", 5}}),
          math::vec3(0.0f, 0.0f, 4.0f)
        );
        editor.pump(2);
        game = resolve_camera_view(context, "game", target);
        CONJURE_REQUIRE_OK(game);
        CONJURE_CHECK_APPROX(game.value().cameraPosition, math::vec3(0.0f, 0.0f, 4.0f));
        CHECK(game.value().target == target);
        // A scene camera is drawn as the runtime presents it: with the debug lines the game draws (what the Game
        // panel shows and what renderer_subsystem gives every camera it presents).
        CHECK(has_flag(game.value().flags, renderer::view_flags::DRAW_DEBUG));
        CHECK_FALSE(has_flag(game.value().flags, renderer::view_flags::NO_POST_PROCESS));

        // An entity by guid is that entity's camera, with its own settings.
        const core::result<renderer::render_view> named = resolve_camera_view(context, low, target);
        CONJURE_REQUIRE_OK(named);
        CONJURE_CHECK_APPROX(named.value().cameraPosition, math::vec3(0.0f, 3.0f, 0.0f));
        CHECK(has_flag(named.value().flags, renderer::view_flags::NO_POST_PROCESS));
        CHECK(has_flag(named.value().flags, renderer::view_flags::DRAW_DEBUG));
        const core::result<renderer::render_view> sideView = resolve_camera_view(context, side, target);
        CONJURE_REQUIRE_OK(sideView);
        CONJURE_CHECK_APPROX(sideView.value().cameraPosition, math::vec3(-7.0f, 0.0f, 0.0f));
        CHECK_FALSE(high.empty());

        const std::string plain = editor.create_entity("Plain");
        CONJURE_CHECK_ERROR(resolve_camera_view(context, plain, target), protocol_error_code::COMPONENT_NOT_FOUND);
        CONJURE_CHECK_ERROR(
          resolve_camera_view(context, core::uuid::generate().to_string(), target),
          protocol_error_code::ENTITY_NOT_FOUND
        );
    }

    TEST_CASE("resolve_camera - the view with the entity it chose, none for the editor camera, errors as the view's") {
        // The Scene view's camera frame names the game camera by its entity (the mockup's "Camera, orthographic 10
        // units"), so resolve_camera tells which entity "game" chose; resolve_camera_view is its view alone.
        editor_test::headless_editor editor = {};
        editor_context &context = editor.context();
        const renderer::render_target_id target = renderer::render_target_id::from_u64(0x0000000100000001ull);
        const core::result<resolved_camera> editorCamera = resolve_camera(context, "editor", target);
        CONJURE_REQUIRE_OK(editorCamera);
        CHECK(editorCamera.value().entity == ecs::entity{});
        CONJURE_CHECK_ERROR(resolve_camera(context, "game", target), protocol_error_code::COMPONENT_NOT_FOUND);

        const std::string side = add_camera(
          editor,
          "Side",
          core::json::object({{"isMain", false}, {"priority", 9}}),
          math::vec3(-7.0f, 0.0f, 0.0f)
        );
        const std::string main = add_camera(editor, "Main", core::json::object({{"priority", 1}}), math::vec3(0.0f));
        editor.pump(2);
        const auto entity_of = [&](const std::string &guid) {
            const std::optional<core::uuid> parsed = core::uuid::parse(guid);
            REQUIRE(parsed.has_value());
            return editor.scene().find_guid(*parsed);
        };
        // "game": the main camera, its view as resolve_camera_view gives it.
        const core::result<resolved_camera> game = resolve_camera(context, "game", target);
        CONJURE_REQUIRE_OK(game);
        CHECK(game.value().entity == entity_of(main));
        const core::result<renderer::render_view> gameView = resolve_camera_view(context, "game", target);
        CONJURE_REQUIRE_OK(gameView);
        CONJURE_CHECK_APPROX(game.value().view.cameraPosition, gameView.value().cameraPosition);
        // A guid: that entity.
        const core::result<resolved_camera> named = resolve_camera(context, side, target);
        CONJURE_REQUIRE_OK(named);
        CHECK(named.value().entity == entity_of(side));
        CONJURE_CHECK_APPROX(named.value().view.cameraPosition, math::vec3(-7.0f, 0.0f, 0.0f));
        CONJURE_CHECK_ERROR(
          resolve_camera(context, core::uuid::generate().to_string(), target),
          protocol_error_code::ENTITY_NOT_FOUND
        );
    }

    TEST_CASE("resolve_camera - game looks at the entities carrying a camera alone, whatever the scene's size") {
        // The Scene view resolves "game" every frame for its camera frame (3.16.10's budget): the choice visits the
        // cameras, never every entity, and still skips a disabled one.
        editor_test::headless_editor editor = {};
        editor_context &context = editor.context();
        const renderer::render_target_id target = renderer::render_target_id::from_u64(0x0000000100000001ull);
        (void) editor.ok("entity.create_many", core::json::object({{"count", 300}}));
        const std::string side = add_camera(
          editor,
          "Side",
          core::json::object({{"isMain", false}, {"priority", 9}}),
          math::vec3(-7.0f, 0.0f, 0.0f)
        );
        const std::string main = add_camera(editor, "Main", core::json::object({{"priority", 1}}), math::vec3(0.0f));
        const std::string off = add_camera(editor, "Off", core::json::object({{"priority", 50}}), math::vec3(3.0f));
        (void) editor.ok("entity.set_enabled", core::json::object({{"entity", off}, {"enabled", false}}));
        editor.pump(2);
        const core::result<resolved_camera> game = resolve_camera(context, "game", target);
        CONJURE_REQUIRE_OK(game);
        CHECK(game.value().entity == editor.scene().find_guid(core::uuid::parse(main).value()));
        CHECK(game.value().examined == 2);
        // As many with ten times the entities.
        (void) editor.ok("entity.create_many", core::json::object({{"count", 3000}}));
        editor.pump(1);
        const core::result<resolved_camera> again = resolve_camera(context, "game", target);
        CONJURE_REQUIRE_OK(again);
        CHECK(again.value().examined == 2);
        // The disabled camera turned on, the highest priority among the main ones: chosen.
        (void) editor.ok("entity.set_enabled", core::json::object({{"entity", off}, {"enabled", true}}));
        editor.pump(2);
        const core::result<resolved_camera> on = resolve_camera(context, "game", target);
        CONJURE_REQUIRE_OK(on);
        CHECK(on.value().entity == editor.scene().find_guid(core::uuid::parse(off).value()));
        CHECK(on.value().examined == 3);
        (void) side;
    }

    TEST_CASE("game_camera - resolve_camera's game without an error, nothing allocated with a camera or without one") {
        // The Scene view asks for the game camera every frame (its camera frame): a scene without a camera is no
        // failure there, and resolve_camera's error for it built a message each frame.
        editor_test::headless_editor editor = {};
        editor_context &context = editor.context();
        const renderer::render_target_id target = renderer::render_target_id::from_u64(0x0000000100000001ull);
        // A first call may set up the world's query for cameras once, as the Scene view's first frame does.
        std::optional<resolved_camera> none = game_camera(context, target);
        CONJURE_CHECK_NO_ALLOCATIONS(none = game_camera(context, target));
        CHECK_FALSE(none.has_value());

        const std::string side = add_camera(
          editor,
          "Side",
          core::json::object({{"isMain", false}, {"priority", 9}}),
          math::vec3(-7.0f, 0.0f, 0.0f)
        );
        const std::string main = add_camera(editor, "Main", core::json::object({{"priority", 1}}), math::vec3(0.0f));
        editor.pump(2);
        std::optional<resolved_camera> chosen = game_camera(context, target);
        CONJURE_CHECK_NO_ALLOCATIONS(chosen = game_camera(context, target));
        REQUIRE(chosen.has_value());
        const core::result<resolved_camera> resolved = resolve_camera(context, "game", target);
        CONJURE_REQUIRE_OK(resolved);
        CHECK(chosen->entity == resolved.value().entity);
        CHECK(chosen->entity == editor.scene().find_guid(core::uuid::parse(main).value()));
        CHECK(chosen->view.target == target);
        CONJURE_CHECK_APPROX(chosen->view.cameraPosition, resolved.value().view.cameraPosition);
        CHECK(chosen->examined == 2);
        (void) side;
    }

    TEST_CASE("game_camera - none without a scene") {
        editor_test::headless_editor_options options = {};
        options.withScene = false;
        editor_test::headless_editor editor(options);
        CHECK_FALSE(game_camera(editor.context(), renderer::render_target_id{}).has_value());
    }

    TEST_CASE("resolve_camera_view - without a scene only the editor camera resolves") {
        editor_test::headless_editor_options options = {};
        options.withScene = false;
        editor_test::headless_editor editor(options);
        const renderer::render_target_id target = renderer::render_target_id::from_u64(0x0000000100000001ull);
        CONJURE_CHECK_OK(resolve_camera_view(editor.context(), "editor", target));
        CONJURE_CHECK_ERROR(resolve_camera_view(editor.context(), "game", target), protocol_error_code::SCENE_NOT_OPEN);
    }

    TEST_CASE("scene_view - owns a render target through ensure, resize, submit and release") {
        log_capture logs = {};
        engine::application application(null_rendering_desc());
        CONJURE_REQUIRE_OK(application.initialise());
        renderer::renderer *instance = application.context().renderer;
        REQUIRE(instance != nullptr);
        {
            scene_view view = {};
            CHECK_FALSE(view.is_valid());
            CHECK(view.owner() == nullptr);
            CHECK_FALSE(view.colour_texture().is_valid());
            CHECK(view.frames_rendered() == 0);
            // Nothing to draw into: a submit is ignored.
            view.submit(renderer::render_view{});
            CHECK(instance->submitted_view_count() == 0);

            CONJURE_REQUIRE_OK(view.ensure(*instance, math::uvec2(320, 180)));
            REQUIRE(view.is_valid());
            CHECK(view.owner() == instance);
            CHECK(view.size() == math::uvec2(320, 180));
            const renderer::render_target_id target = view.target();
            const renderer::gpu_texture_id colour = view.colour_texture();
            CHECK(colour.is_valid());
            REQUIRE(instance->get_render_target(target) != nullptr);
            CHECK(instance->get_render_target(target)->size() == math::uvec2(320, 180));

            // The same size again does nothing; another size resizes in place, keeping the target and its
            // colour texture id, which is what keeps a registered ImGui texture valid.
            CONJURE_REQUIRE_OK(view.ensure(*instance, math::uvec2(320, 180)));
            CONJURE_REQUIRE_OK(view.ensure(*instance, math::uvec2(640, 400)));
            CHECK(view.target() == target);
            CHECK(view.colour_texture() == colour);
            CHECK(view.size() == math::uvec2(640, 400));
            CHECK(instance->get_render_target(target)->size() == math::uvec2(640, 400));
            // A zero side is clamped to one pixel instead of failing: a collapsed panel still has a picture.
            CONJURE_REQUIRE_OK(view.ensure(*instance, math::uvec2(0, 50)));
            CHECK(view.size() == math::uvec2(1, 50));

            // A submitted view is drawn into this view's target, whatever target it named.
            view.submit(make_editor_camera_view(editor_camera{}, renderer::render_target_id{}, true));
            CHECK(instance->submitted_view_count() == 1);
            CONJURE_REQUIRE_OK(application.step_frame());
            CHECK(instance->stats().viewsRendered == 1);
            CHECK(view.frames_rendered() == 1);

            // A target destroyed behind the view's back is made again.
            instance->destroy_render_target(target);
            CONJURE_REQUIRE_OK(view.ensure(*instance, math::uvec2(64, 64)));
            CHECK(view.is_valid());
            CHECK(view.size() == math::uvec2(64, 64));

            const renderer::render_target_id last = view.target();
            view.release();
            CHECK_FALSE(view.is_valid());
            CHECK(instance->get_render_target(last) == nullptr);

            // forget() lets go without destroying: for an owner that cannot know the renderer is alive.
            CONJURE_REQUIRE_OK(view.ensure(*instance, math::uvec2(32, 32)));
            const renderer::render_target_id kept = view.target();
            view.forget();
            CHECK_FALSE(view.is_valid());
            CHECK(view.owner() == nullptr);
            CHECK(instance->get_render_target(kept) != nullptr);
            instance->destroy_render_target(kept);

            // The destructor releases what is left.
            CONJURE_REQUIRE_OK(view.ensure(*instance, math::uvec2(16, 16)));
        }
        application.shutdown();
    }

    TEST_CASE("regression - code sweep F104 a screenshot is captured only after a frame drew the camera's view") {
        log_capture logs = {};
        temp_directory directory("editor_scene_view_shot");
        engine::application application(null_rendering_desc());
        CONJURE_REQUIRE_OK(application.initialise());
        renderer::renderer *instance = application.context().renderer;
        REQUIRE(instance != nullptr);
        {
            // Declared after the application so it is destroyed first, as editor_application does it.
            editor_context context(application, nullptr, editor_display_mode::HEADLESS_OFFSCREEN);
            // On the null device the context installs no backend (there are no pixels); the backend itself
            // works there and reads back zeros, which is enough to follow its frames.
            CHECK_FALSE(context.screenshots().available());
            context.screenshots().set_backend(make_renderer_screenshot_backend(context, *instance));
            std::optional<protocol_response> answer = std::nullopt;
            const u32 client = context.events().register_client({});
            context.register_response_sink(client, [&answer](const protocol_response &response) {
                answer = response;
            });

            const std::filesystem::path path = directory.path() / "view.png";
            protocol_request request = {};
            request.id = make_id(1);
            request.command = "view.screenshot";
            request.args = core::json::object({
              {"path", path.generic_string()},
              {"width", 48},
              {"height", 32},
              {"waitFrames", 1},
            });
            request.clientId = client;
            CHECK_FALSE(context.dispatcher().dispatch(request).has_value());
            REQUIRE(context.screenshots().pending_count() == 1);
            // The request made the view known for the frame being built.
            CHECK(instance->submitted_view_count() == 1);

            // The tick of the same frame, before anything was rendered: the request used to be captured here,
            // an empty target. Now it waits, and the view is asked for again.
            context.tick();
            CHECK(context.screenshots().pending_count() == 1);
            CHECK_FALSE(answer.has_value());

            // Frame 1 draws it; waitFrames 1 asks for one more drawn frame before the capture.
            CONJURE_REQUIRE_OK(application.step_frame());
            CHECK(instance->stats().viewsRendered == 1);
            context.tick();
            CHECK(context.screenshots().pending_count() == 1);
            CONJURE_REQUIRE_OK(application.step_frame());
            CHECK(instance->stats().viewsRendered == 1);
            context.tick();
            CHECK(context.screenshots().pending_count() == 0);
            // The PNG is written on a job-system worker: the wait is bounded by time, not by frames (code sweep FT2).
            const bool answered = editor_test::step_until(
              [&application, &context]() {
                  CONJURE_REQUIRE_OK(application.step_frame());
                  context.tick();
              },
              [&answer]() { return answer.has_value(); }
            );
            REQUIRE(answered);
            REQUIRE_MESSAGE(answer->ok, answer->errorMessage);
            CHECK(answer->result.root()["width"].as_i64() == 48);
            CHECK(answer->result.root()["height"].as_i64() == 32);
            CHECK(std::filesystem::is_regular_file(path));
            // The capture gave its target back, and nothing is queued for later frames.
            CONJURE_REQUIRE_OK(application.step_frame());
            CHECK(instance->stats().viewsRendered == 0);

            // A camera that does not exist fails when the request is made.
            answer.reset();
            request.id = make_id(2);
            request.args = core::json::object({{"path", path.generic_string()}, {"camera", "game"}});
            const std::optional<protocol_response> refused = context.dispatcher().dispatch(request);
            if (refused.has_value()) {
                answer = refused;
            }
            for (u32 frame = 0; frame < 10 && !answer.has_value(); ++frame) {
                context.tick();
                CONJURE_REQUIRE_OK(application.step_frame());
            }
            REQUIRE(answer.has_value());
            CHECK_FALSE(answer->ok);
            CHECK(context.screenshots().pending_count() == 0);

            // A request still waiting when the engine goes: cancelled, and the backend lets go of its target
            // without calling into a renderer that may no longer exist.
            answer.reset();
            request.id = make_id(3);
            request.args = core::json::object({{"path", path.generic_string()}, {"waitFrames", 1000}});
            CHECK_FALSE(context.dispatcher().dispatch(request).has_value());
            CHECK(context.screenshots().pending_count() == 1);
            context.unregister_response_sink(client);
            context.events().unregister_client(client);
            application.shutdown();
        }
    }

    TEST_CASE("regression - real-window RW2: view.screenshot is the opaque Scene view grey where nothing drew [gpu]") {
        CONJURE_TEST_REQUIRE(precondition::SOFTWARE_GPU_ADAPTER);
        log_capture logs = {};
        temp_directory directory("editor_scene_view_opaque_shot");
        engine::application application(null_rendering_desc());
        CONJURE_REQUIRE_OK(application.initialise());
        // The editor's engine renders on the null device; the screenshot backend draws on a WARP renderer of its
        // own, which this case drives one frame at a time as the engine's frame loop would.
        renderer_support::headless_renderer gpu = renderer_support::make_headless_renderer(true);
        {
            // Declared after the application and the WARP renderer, so it and its backend go first.
            editor_context context(application, nullptr, editor_display_mode::HEADLESS_OFFSCREEN);
            context.screenshots().set_backend(make_renderer_screenshot_backend(context, *gpu));
            // The 3D editor camera is post-processed (automatic exposure, bloom, the tonemap curve); the 2D one
            // draws with NO_POST_PROCESS. Either way the PNG must be opaque.
            SUBCASE("the 3D view, post-processed") {
                context.set_view_mode(editor_context::view_mode::THREE_D);
            }
            SUBCASE("the 2D view, without post-processing") {
                context.set_view_mode(editor_context::view_mode::TWO_D);
            }
            const bool twoD = context.current_view_mode() == editor_context::view_mode::TWO_D;
            CAPTURE(twoD);
            std::optional<protocol_response> answer = std::nullopt;
            const u32 client = context.events().register_client({});
            context.register_response_sink(client, [&answer](const protocol_response &response) {
                answer = response;
            });

            const std::filesystem::path path = directory.path() / "empty.png";
            protocol_request request = {};
            request.id = make_id(1);
            request.command = "view.screenshot";
            request.args = core::json::object({
              {"path", path.generic_string()},
              {"camera", "editor"},
              {"width", 48},
              {"height", 32},
              {"waitFrames", 1},
            });
            request.clientId = client;
            CHECK_FALSE(context.dispatcher().dispatch(request).has_value());
            REQUIRE(context.screenshots().pending_count() == 1);
            // The capture waits for drawn frames and its PNG is written on a job-system worker: the wait is bounded
            // by time, not by frames (code sweep FT2).
            const bool answered = editor_test::step_until(
              [&gpu, &application, &context]() {
                  (void) gpu->begin_extract();
                  gpu->end_extract();
                  CONJURE_REQUIRE_OK(gpu->render_frame());
                  CONJURE_REQUIRE_OK(application.step_frame());
                  context.tick();
              },
              [&answer]() { return answer.has_value(); }
            );
            REQUIRE(answered);
            REQUIRE_MESSAGE(answer->ok, answer->errorMessage);

            const core::result<core::image> written = core::image::load_file(path);
            CONJURE_REQUIRE_OK(written);
            const core::image &image = written.value();
            REQUIRE(image.width() == 48);
            REQUIRE(image.height() == 32);
            // The scene is empty, so every pixel is "where nothing drew": the Scene view's grey, opaque. A screenshot
            // never keeps the coverage as alpha, as the Scene panel's own picture does.
            u32 otherPixels = 0;
            for (u32 y = 0; y < image.height(); ++y) {
                for (u32 x = 0; x < image.width(); ++x) {
                    otherPixels += image.pixel(x, y) != SCENE_VIEW_BACKGROUND ? 1u : 0u;
                }
            }
            const core::rgba8 centre = image.pixel(24, 16);
            CAPTURE(static_cast<i32>(centre.r));
            CAPTURE(static_cast<i32>(centre.g));
            CAPTURE(static_cast<i32>(centre.b));
            CAPTURE(static_cast<i32>(centre.a));
            CHECK(otherPixels == 0);
            CHECK(centre == SCENE_VIEW_BACKGROUND);
            context.unregister_response_sink(client);
            context.events().unregister_client(client);
            application.shutdown();
        }
        CHECK(logs.count(core::log_level::ERR) == 0);
    }
}

#endif
