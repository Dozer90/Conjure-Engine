#include "conjure/testing/doctest.h"

#include "editor_test_support.h"

#include "conjure/testing/log_capture.h"

#include "conjure/core/json/document.h"
#include "conjure/core/math.h"
#include "conjure/editor/command_registry.h"
#include "conjure/editor/editor_camera.h"
#include "conjure/editor/editor_command.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/editor_error.h"
#include "conjure/editor/protocol/protocol_message.h"
#include "conjure/engine/application.h"
#include "conjure/engine/engine_config.h"

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

// The view.* commands of the 2D view's zoom and the Scene view's gizmos (docs/design/04b_editor_widget_kit.md
// 3.16.12): view.set_mode 2d at a zoom of 100 % (editor_camera::DEFAULT_ORTHOGRAPHIC_HEIGHT), the zoom view.get_camera,
// view.mode and view.set_mode report (null in 3d), and view.debug_draw's flags: the gizmos, the Scene view's own
// overlays, grid, bounds and physics (3.16.12), and its info readouts (editor UX round 2, item 8; how the Scene view
// draws them: tests/editor/ui/panels/test_viewport_panel.cpp).
// The catalogue fixtures under data/commands/ pin the replies; these cases follow a session through them.

using namespace conjure;
using namespace conjure::editor;

namespace {
    /// <summary>
    /// The reply to one request through the context's dispatcher, as an in-process client sends it.
    /// </summary>
    [[nodiscard]] protocol_response send(editor_context &context, std::string_view command, core::json::document args) {
        protocol_request request = {};
        request.id = make_id(1);
        request.command = std::string(command);
        request.args = std::move(args);
        // A synchronous command always answers at once; a CHECK, so a caller's engine still shuts down.
        const std::optional<protocol_response> response = context.dispatcher().dispatch(request);
        CHECK(response.has_value());
        return response.value_or(protocol_response{});
    }
}

TEST_SUITE("editor/commands_view") {

    TEST_CASE("view.set_camera - a null far returns to fitting and a number fixes the limit") {
        editor_test::headless_editor editor = {};
        auto &camera = editor.context().camera();
        const auto initial = editor.ok("view.get_camera");
        CHECK(initial.root()["autoFar"].as_bool());
        CHECK(initial.root()["far"].as_f32() == 1000.0f);
        (void) editor.ok("view.set_camera", core::json::object({{"far", 25}}));
        camera.fit_far(5000.0);
        CHECK(camera.far_plane() == 25.0f);
        (void) editor.ok("view.set_camera", core::json::object({{"fov", 55}}));
        const auto fixed = editor.ok("view.get_camera");
        REQUIRE(fixed.root()["autoFar"].is_bool());
        CHECK_FALSE(fixed.root()["autoFar"].as_bool());
        CHECK(fixed.root()["far"].as_f32() == 25.0f);
        const auto reset = core::json::object({{"far", nullptr}});
        (void) editor.ok("view.set_camera", reset);
        camera.fit_far(5000.0);
        CHECK(camera.far_plane() == doctest::Approx(5050.0f));
        const auto fitted = editor.ok("view.get_camera");
        CHECK(fitted.root()["autoFar"].as_bool());
        CHECK(fitted.root()["far"].as_f32() == 1000.0f);
        (void) editor.ok("view.set_camera", core::json::object({{"near", 1200}, {"far", 2000}}));
        CHECK(editor.fail("view.set_camera", reset) == protocol_error_code::INVALID_ARGS);
        CHECK(camera.far_plane() == 2000.0f);
        CHECK_FALSE(editor.ok("view.get_camera").root()["autoFar"].as_bool());
        (void) editor.ok("view.set_camera", core::json::object({{"near", 0.5}, {"far", nullptr}}));
        CHECK(editor.ok("view.get_camera").root()["autoFar"].as_bool());
    }

    TEST_CASE("view.set_mode - 2D follows the flown centre at the last authored depth") {
        editor_test::headless_editor editor = {};
        auto &camera = editor.context().camera();
        camera.set_look_at(math::vec3(0.0f, 0.0f, 13.0f), math::vec3(0.0f, 0.0f, 3.0f));
        SUBCASE("a target set by the client") {
            (void) editor.ok("view.set_camera", core::json::object({{"target", core::json::array({0, 0, 7})}}));
        }
        SUBCASE("a focus") {
            camera.focus(math::aabb::from_center_extents(math::vec3(0.0f, 0.0f, -2.0f), math::vec3(1.0f)));
        }
        const auto depth = camera.target().z;
        camera.fly({.axes = math::vec3(1.0f), .seconds = 0.1f, .speed = 200.0f});
        const auto flown = camera.target();
        REQUIRE(flown.z != depth);
        (void) editor.ok("view.set_camera", core::json::object({{"orthographic", true}}));
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
        CHECK(camera.target().x == flown.x);
        CHECK(camera.target().y == flown.y);
        CHECK(camera.target().z == depth);
        CHECK(camera.position().z == depth + 10.0f);
    }

    TEST_CASE("view.set_mode - 2d looks down z at the target at 100 %, whatever the zoom before") {
        editor_test::headless_editor editor = {};
        // 3d has no zoom: null.
        CHECK(editor.ok("view.get_camera").root()["zoom"].is_null());
        CHECK(editor.ok("view.mode").root()["zoom"].is_null());
        // An orthographic 3d camera zoomed in: switching to 2d starts the 2D view at its 100 %.
        (void) editor.ok("view.set_camera", core::json::object({{"orthographic", true}, {"orthographicHeight", 3.0f}}));
        const core::json::document twoD = editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
        CHECK(twoD.root()["mode"].as_string() == "2d");
        CHECK(twoD.root()["orthographic"].as_bool());
        CHECK(twoD.root()["zoom"].as_f64() == doctest::Approx(100.0));
        CHECK(editor.context().camera().orthographic_height() == editor_camera::DEFAULT_ORTHOGRAPHIC_HEIGHT);
        // Zoomed in the 2D view (the wheel scales the height): the zoom follows, in percent.
        editor.context().camera().zoom(0.5f);
        core::json::document camera = editor.ok("view.get_camera");
        CHECK(camera.root()["mode"].as_string() == "2d");
        CHECK(camera.root()["zoom"].as_f64() == doctest::Approx(200.0));
        CHECK(editor.ok("view.mode").root()["zoom"].as_f64() == doctest::Approx(200.0));
        (void) editor.ok("view.set_camera", core::json::object({{"orthographicHeight", 40.0f}}));
        CHECK(editor.ok("view.get_camera").root()["zoom"].as_f64() == doctest::Approx(25.0));
        // view.set_mode 2d again goes back to 100 %.
        CHECK(editor.ok("view.set_mode", core::json::object({{"mode", "2d"}})).root()["zoom"].as_f64() ==
          doctest::Approx(100.0));
        // Back in 3d the zoom is null again, and the 3d camera keeps the height it was left with.
        editor.context().camera().zoom(2.0f);
        const core::json::document threeD = editor.ok("view.set_mode", core::json::object({{"mode", "3d"}}));
        CHECK(threeD.root()["zoom"].is_null());
        CHECK_FALSE(threeD.root()["orthographic"].as_bool());
        CHECK(editor.context().camera().orthographic_height() == doctest::Approx(20.0f));
    }

    TEST_CASE("regression - phase4b follow-3 a 2d view with a tiny or huge height still reports a finite zoom") {
        // view.set_camera took a height of 2e-38: the zoom view.mode and view.get_camera report overflowed to infinity.
        editor_test::headless_editor editor = {};
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
        (void) editor.ok("view.set_camera", core::json::object({{"orthographicHeight", 2.0e-38f}}));
        CHECK(editor.context().camera().orthographic_height() == editor_camera::MIN_ORTHOGRAPHIC_HEIGHT);
        for (const std::string_view command : {"view.mode", "view.get_camera"}) {
            CAPTURE(command);
            const core::json::document reply = editor.ok(command);
            REQUIRE(reply.root()["zoom"].is_number());
            CHECK(reply.root()["zoom"].as_f64() == doctest::Approx(100000.0));
        }
        (void) editor.ok("view.set_camera", core::json::object({{"orthographicHeight", 1.0e30f}}));
        const core::json::document far = editor.ok("view.mode");
        REQUIRE(far.root()["zoom"].is_number());
        CHECK(far.root()["zoom"].as_f64() > 0.0);
        CHECK(editor.ok("view.get_camera").root()["orthographicHeight"].as_f64() ==
          doctest::Approx(editor_camera::MAX_ORTHOGRAPHIC_HEIGHT));
    }

    TEST_CASE("view.debug_draw - reports and sets the gizmos flag, on by default, beside the other three") {
        testing::log_capture log = {};
        // An --offscreen session (view.debug_draw needs a viewport) over an engine without a renderer, as
        // test_screenshot_service.cpp makes one.
        engine::application_desc desc = {};
        desc.config = engine::engine_config::headless_defaults();
        desc.config.scripting.enabled = false;
        engine::application application(std::move(desc));
        CONJURE_REQUIRE_OK(application.initialise());
        // Declared after the application so it is destroyed first; the engine shuts down while the context's module
        // consumer is still alive, as editor_application::shutdown does it.
        editor_context context(application, nullptr, editor_display_mode::HEADLESS_OFFSCREEN);
        // CHECKs only, so the engine always shuts down before the context goes.
        CHECK(context.debug_draw().gizmos);
        protocol_response reply = send(context, "view.debug_draw", core::json::document::object());
        CHECK(reply.ok);
        CHECK(reply.result.root()["gizmos"].as_bool());
        CHECK(reply.result.root()["grid"].as_bool());
        CHECK_FALSE(reply.result.root()["bounds"].as_bool());
        CHECK_FALSE(reply.result.root()["physics"].as_bool());
        // Off: only the gizmos flag changes.
        reply = send(context, "view.debug_draw", core::json::object({{"gizmos", false}}));
        CHECK(reply.ok);
        CHECK_FALSE(reply.result.root()["gizmos"].as_bool());
        CHECK_FALSE(context.debug_draw().gizmos);
        CHECK(context.debug_draw().grid);
        // The others leave it as it is.
        reply = send(context, "view.debug_draw", core::json::object({{"grid", false}, {"bounds", true}}));
        CHECK(reply.ok);
        CHECK_FALSE(reply.result.root()["gizmos"].as_bool());
        CHECK_FALSE(context.debug_draw().grid);
        CHECK(context.debug_draw().bounds);
        // On again.
        reply = send(context, "view.debug_draw", core::json::object({{"gizmos", true}}));
        CHECK(reply.ok);
        CHECK(reply.result.root()["gizmos"].as_bool());
        CHECK(context.debug_draw().gizmos);
        // Not a boolean: refused by the catalogue's schema, the flag kept.
        reply = send(context, "view.debug_draw", core::json::object({{"gizmos", "off"}}));
        CHECK_FALSE(reply.ok);
        CHECK(reply.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(context.debug_draw().gizmos);
        application.shutdown();
    }

    TEST_CASE("view.debug_draw - grid, bounds, physics, icons and info each set alone, the reply holding six flags") {
        testing::log_capture log = {};
        engine::application_desc desc = {};
        desc.config = engine::engine_config::headless_defaults();
        desc.config.scripting.enabled = false;
        engine::application application(std::move(desc));
        CONJURE_REQUIRE_OK(application.initialise());
        editor_context context(application, nullptr, editor_display_mode::HEADLESS_OFFSCREEN);
        struct flag_case {
            std::string_view name = {};
            bool *flag = nullptr;
        };
        editor_context::debug_draw_flags &flags = context.debug_draw();
        // editor UX round 2, item 8: info is one of the flags, set alone as the others are.
        CHECK(flags.icons);
        const std::array<flag_case, 5> cases = {{
            {"physics", &flags.physics},
            {"icons", &flags.icons},
            {"bounds", &flags.bounds},
            {"grid", &flags.grid},
            {"info", &flags.info},
        }};
        for (const flag_case &entry : cases) {
            CAPTURE(entry.name);
            const editor_context::debug_draw_flags before = flags;
            const bool wanted = !*entry.flag;
            const protocol_response reply =
              send(context, "view.debug_draw", core::json::object({{entry.name, wanted}}));
            CHECK(reply.ok);
            CHECK(*entry.flag == wanted);
            CHECK(reply.result.root()[entry.name].as_bool() == wanted);
            // The others are as they were, and the reply carries all six.
            for (const flag_case &other : cases) {
                if (other.flag != entry.flag) {
                    CHECK(reply.result.root()[other.name].as_bool() == *other.flag);
                }
            }
            CHECK(flags.gizmos == before.gizmos);
            CHECK(reply.result.root()["gizmos"].as_bool() == flags.gizmos);
            // Not a boolean: refused, the flag kept.
            const protocol_response refused = send(context, "view.debug_draw", core::json::object({{entry.name, 1}}));
            CHECK_FALSE(refused.ok);
            CHECK(refused.errorCode == protocol_error_code::INVALID_ARGS);
            CHECK(*entry.flag == wanted);
        }
        // The catalogue says what the three are and where they never show: no screenshot shows them, the editor
        // camera's included (the review: it named a scene camera's alone, so an agent checking the colliders with
        // view.screenshot through the editor camera read their absence as missing colliders).
        const command_descriptor *described = context.registry().find("view.debug_draw");
        REQUIRE(described != nullptr);
        CHECK(described->summary.find("Scene view") != std::string::npos);
        CHECK(described->summary.find("never in the Game view") != std::string::npos);
        CHECK(described->summary.find("any screenshot (the editor camera's included)") != std::string::npos);
        application.shutdown();
    }

    TEST_CASE("view.debug_draw - info is set, returned and refused headless like the other flags") {
        // editor UX round 2, item 8: the Scene view's info readouts (the stats card and the cursor chip) are off by
        // default, set by view.debug_draw {info} and returned with the other flags; not a boolean is refused; without a
        // viewport the command is NOT_AVAILABLE, the flag kept.
        testing::log_capture log = {};
        engine::application_desc desc = {};
        desc.config = engine::engine_config::headless_defaults();
        desc.config.scripting.enabled = false;
        engine::application application(std::move(desc));
        CONJURE_REQUIRE_OK(application.initialise());
        editor_context context(application, nullptr, editor_display_mode::HEADLESS_OFFSCREEN);
        CHECK_FALSE(context.debug_draw().info);
        protocol_response reply = send(context, "view.debug_draw", core::json::document::object());
        CHECK(reply.ok);
        CHECK(reply.result.root()["info"].is_bool());
        CHECK_FALSE(reply.result.root()["info"].as_bool(true));
        reply = send(context, "view.debug_draw", core::json::object({{"info", true}}));
        CHECK(reply.ok);
        CHECK(reply.result.root()["info"].as_bool());
        CHECK(context.debug_draw().info);
        // The other flags are left as they were.
        CHECK(context.debug_draw().grid);
        CHECK(context.debug_draw().gizmos);
        CHECK_FALSE(context.debug_draw().bounds);
        CHECK_FALSE(context.debug_draw().physics);
        reply = send(context, "view.debug_draw", core::json::object({{"info", "on"}}));
        CHECK_FALSE(reply.ok);
        CHECK(reply.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(context.debug_draw().info);
        reply = send(context, "view.debug_draw", core::json::object({{"info", false}}));
        CHECK(reply.ok);
        CHECK_FALSE(context.debug_draw().info);
        // The summary says what it shows.
        const command_descriptor *described = context.registry().find("view.debug_draw");
        REQUIRE(described != nullptr);
        CHECK(described->summary.find("info readouts (the stats card and the cursor chip)") != std::string::npos);
        application.shutdown();

        // Without a viewport: NOT_AVAILABLE, the flag kept.
        editor_test::headless_editor editor = {};
        CHECK(editor.fail("view.debug_draw", core::json::object({{"info", true}})) ==
          protocol_error_code::NOT_AVAILABLE);
        CHECK_FALSE(editor.context().debug_draw().info);
    }

    TEST_CASE("view.debug_draw - a headless session without a viewport cannot change Icons") {
        editor_test::headless_editor editor = {};
        CHECK(editor.fail("view.debug_draw", core::json::object({{"icons", false}})) ==
          protocol_error_code::NOT_AVAILABLE);
        CHECK(editor.context().debug_draw().icons);
    }

    TEST_CASE("view.debug_draw - without a viewport the gizmos flag is NOT_AVAILABLE too") {
        editor_test::headless_editor editor = {};
        CHECK(editor.fail("view.debug_draw", core::json::object({{"gizmos", false}})) ==
          protocol_error_code::NOT_AVAILABLE);
        CHECK(editor.context().debug_draw().gizmos);
    }

    TEST_CASE("view.set_debug_view - sets the editor's shading mode and view.debug_view reports it") {
        editor_test::headless_editor editor = {};
        editor_context &context = editor.context();
        CHECK(editor.ok("view.debug_view").root()["mode"].as_string() == "lit");
        const usize undoBefore = context.undo().size();
        const core::json::document occlusion =
          editor.ok("view.set_debug_view", core::json::object({{"mode", "ambient_occlusion"}}));
        CHECK(occlusion.root()["mode"].as_string() == "ambient_occlusion");
        CHECK(context.current_shading_mode() == editor_context::shading_mode::AMBIENT_OCCLUSION);
        CHECK(editor.ok("view.debug_view").root()["mode"].as_string() == "ambient_occlusion");
        // Editor state like the view mode: no history entry, and the view mode is left alone.
        CHECK(context.undo().size() == undoBefore);
        CHECK(context.current_view_mode() == editor_context::view_mode::THREE_D);
        // Setting the mode it already has is no error.
        (void) editor.ok("view.set_debug_view", core::json::object({{"mode", "ambient_occlusion"}}));
        CHECK(context.current_shading_mode() == editor_context::shading_mode::AMBIENT_OCCLUSION);
        (void) editor.ok("view.set_debug_view", core::json::object({{"mode", "lit"}}));
        CHECK(context.current_shading_mode() == editor_context::shading_mode::LIT);
        CHECK(editor.ok("view.debug_view").root()["mode"].as_string() == "lit");
    }

    TEST_CASE("view.set_debug_view - an unknown mode is INVALID_ARGS") {
        editor_test::headless_editor editor = {};
        editor_context &context = editor.context();
        (void) editor.ok("view.set_debug_view", core::json::object({{"mode", "ambient_occlusion"}}));
        for (const std::string_view mode : {"wireframe", "", "LIT", "Ambient_Occlusion"}) {
            CAPTURE(mode);
            CHECK(
              editor.fail("view.set_debug_view", core::json::object({{"mode", mode}})) ==
              protocol_error_code::INVALID_ARGS
            );
            CHECK(context.current_shading_mode() == editor_context::shading_mode::AMBIENT_OCCLUSION);
        }
        CHECK(editor.fail("view.set_debug_view") == protocol_error_code::INVALID_ARGS);
        const core::json::document number = core::json::object({{"mode", 1}});
        CHECK(editor.fail("view.set_debug_view", number) == protocol_error_code::INVALID_ARGS);
        CHECK(context.current_shading_mode() == editor_context::shading_mode::AMBIENT_OCCLUSION);
    }
}
