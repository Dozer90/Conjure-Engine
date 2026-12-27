#include "conjure/testing/doctest.h"

#include "conjure/testing/headless_engine.h"
#include "conjure/testing/test_environment.h"
#include "bindings_test_support.h"

#include "conjure/bindings/bindings_subsystem.h"
#include "conjure/bindings/native_api_entries.h"
#include "conjure/core/json/document.h"
#include "conjure/core/platform_detect.h"
#include "conjure/core/result.h"
#include "conjure/core/string_id.h"
#include "conjure/core/types.h"
#include "conjure/engine/application.h"
#include "conjure/engine/engine_context.h"
#include "conjure/scene/components.h"
#include "conjure/scene/scene.h"
#include "conjure/scripting/native_api.h"
#include "conjure/scripting/script_class_registry.h"
#include "conjure/scripting/script_component.h"
#include "conjure/scripting/script_runtime.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "engine/subsystems/renderer_components.h"
    #include "engine/subsystems/renderer_subsystem.h"

    #include "conjure/renderer/camera.h"
    #include "conjure/renderer/components.h"
    #include "conjure/renderer/debug_draw.h"
    #include "conjure/renderer/render_scene.h"
#endif

#include <array>
#include <filesystem>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

// The debug drawing of a running engine (wave 3 GAP-CSHARP 2.5, 8 L5): the renderer subsystem publishes its
// debug_draw as engine_context::debugDraw (never in Distribution), the bindings copy it, and a line and a label
// drawn through the filled native table, or by a C# script, reach the debug vertices the frame's extraction
// appends. Runs a testing::headless_engine with the renderer on the null rhi device and the scripting bindings
// added through headless_engine_options::addSubsystems, as the editor and the runtime add them.

using namespace conjure;
using namespace conjure::bindings;
using namespace conjure::testing;
using namespace bindings_test;

namespace {

    constexpr std::string_view LABEL = "-";

    /// <summary>
    /// The headless_engine_options::addSubsystems hook: the scripting bindings, a user subsystem.
    /// </summary>
    void add_bindings(engine::application &application) {
        application.add_subsystem(std::make_unique<scripting_bindings_subsystem>());
    }

    /// <summary>
    /// The renderer on the null device, the null script host and the bindings; no physics or audio, so nothing
    /// but the test draws into the frame.
    /// </summary>
    [[nodiscard]] headless_engine_options draw_options() {
        headless_engine_options options = {};
        options.jobThreadCount = 0;
        options.enablePhysics = false;
        options.enableAudio = false;
        options.enableScripting = true;
        options.useNullScriptHost = true;
        options.addSubsystems = &add_bindings;
        return options;
    }

    /// <summary>
    /// Draws one line from the origin to +X and LABEL at the origin through the filled native table.
    /// </summary>
    void draw_line_and_label(headless_engine &engine, float seconds) {
        REQUIRE(engine.context().scripting != nullptr);
        conjure_native_api &api = engine.context().scripting->native_api();
        const conjure_vec3 origin = {0.0f, 0.0f, 0.0f};
        const conjure_vec3 end = {1.0f, 0.0f, 0.0f};
        const utf8_argument label = utf8(LABEL);
        CHECK(api.diagnostics_draw_line(&origin, &end, 0xFFFFFFFFu, seconds) == 0);
        CHECK(api.diagnostics_draw_text(&origin, label.data, label.length, 0xFFFFFFFFu, seconds) == 0);
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    // Where create_camera puts a camera unless told otherwise: on +Z, looking down -Z at LABEL on the origin.
    constexpr math::vec3 CAMERA_EYE = math::vec3(0.0f, 0.0f, 5.0f);

    /// <summary>
    /// A camera at 'eye' looking down -Z, and one frame so its render_world_transform exists.
    /// </summary>
    void create_camera(
      headless_engine &engine,
      const math::vec3 &eye = CAMERA_EYE,
      const renderer::camera_component &component = {}
    ) {
        scene::scene &active = engine.active_scene();
        const core::result<ecs::entity> entity = active.create_entity(core::string_id("camera"));
        CONJURE_REQUIRE_OK(entity);
        scene::local_transform where = {};
        where.position = eye;
        CONJURE_REQUIRE_OK(active.set_local_transform(entity.value(), where));
        CONJURE_REQUIRE_OK(engine.world().add<renderer::camera_component>(entity.value(), component));
        engine.step_frames(1);
    }

    /// <summary>
    /// False, with a MESSAGE naming the reason, when the fixture could not start the renderer (no shader index in
    /// this build): the publication cannot be exercised then.
    /// </summary>
    [[nodiscard]] bool renderer_running(const headless_engine &engine) {
        if (engine.renderer_enabled()) {
            return true;
        }
        MESSAGE("the renderer is not running on the null device in this build (no shader index): not exercised");
        return false;
    }

#if !CONJURE_DISTRIBUTION
    /// <summary>
    /// The engine's published drawer, or nullptr (with renderer_running's MESSAGE) when the renderer is not running.
    /// </summary>
    [[nodiscard]] const renderer::debug_draw *running_drawer(const headless_engine &engine) {
        if (!renderer_running(engine)) {
            return nullptr;
        }
        return engine.context().debugDraw;
    }

    constexpr std::string_view DRAW_PROBE = "Conjure.TestScripts.DrawProbe";

    // The framebuffer the view cases give the null window, so no expectation depends on its default size.
    constexpr u32 WINDOW_WIDTH = 800;
    constexpr u32 WINDOW_HEIGHT = 600;

    /// <summary>
    /// LABEL at the origin as a drawer of the test's own expands it against 'view', so an expectation does not
    /// restate the font: the size and place of its strokes say which camera, height and UI scale it was for.
    /// </summary>
    [[nodiscard]] std::vector<renderer::debug_vertex> expected_label(const renderer::debug_text_view &view) {
        renderer::debug_draw reference = {};
        reference.text(math::vec3(0.0f), LABEL, math::vec4(1.0f));
        renderer::debug_draw_buffer frame = {};
        reference.append_to(frame, view);
        return std::vector<renderer::debug_vertex>(frame.overlay().begin(), frame.overlay().end());
    }

    /// <summary>
    /// The vertices debug_draw expands for LABEL against the default camera at CAMERA_EYE.
    /// </summary>
    [[nodiscard]] u32 label_vertices() {
        const renderer::debug_text_view view = camera_text_view(CAMERA_EYE, renderer::camera(), 720.0f, 1.0f);
        return static_cast<u32>(expected_label(view).size());
    }

    /// <summary>
    /// Gives the null window a WINDOW_WIDTH x WINDOW_HEIGHT framebuffer at content scale and UI scale 1.
    /// </summary>
    void size_window(headless_engine &engine) {
        engine.window().simulate_content_scale(math::vec2(1.0f));
        engine.window().simulate_resize(WINDOW_WIDTH, WINDOW_HEIGHT);
    }

    /// <summary>
    /// Queues LABEL at the origin on the engine's drawer for this frame and runs one extraction of the world into
    /// a scene of the test's (render_extract_runner: the null device's frame loop never hands back the scene it
    /// extracted), returning the overlay vertices the extraction drew.
    /// </summary>
    [[nodiscard]] std::vector<renderer::debug_vertex> extracted_label(headless_engine &engine) {
        conjure::engine::renderer_subsystem *subsystem =
          conjure::engine::renderer_subsystem::find(engine.application().subsystems());
        REQUIRE(subsystem != nullptr);
        REQUIRE(engine.context().debugDraw != nullptr);
        engine.context().debugDraw->text(math::vec3(0.0f), LABEL, math::vec4(1.0f));
        renderer::render_scene extracted = {};
        conjure::engine::render_extract_runner extraction(engine.context(), *subsystem);
        extraction.run(extracted);
        const std::span<const renderer::debug_vertex> overlay = extracted.debugDraw.overlay();
        return std::vector<renderer::debug_vertex>(overlay.begin(), overlay.end());
    }
#endif
#endif
}

TEST_SUITE("bindings/debug_draw_engine") {

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER && !CONJURE_DISTRIBUTION
    TEST_CASE("regression - code sweep W3-CS-L5 the engine publishes its debug drawer to the bindings") {
        // engine_context had no debug-draw member, so binding_context::from left debugDraw null and every
        // Diagnostics.Draw call drew nothing outside the bindings' own test fixture.
        headless_engine engine(draw_options());
        if (!renderer_running(engine)) {
            return;
        }
        renderer::debug_draw *published = engine.context().debugDraw;
        CHECK(published != nullptr);
        CHECK(binding_context::from(engine.context()).debugDraw == published);
        scripting_bindings_subsystem *bindings = find_bindings(engine.application());
        REQUIRE(bindings != nullptr);
        CHECK(bindings->is_filled());
        CHECK(bindings->context().debugDraw == published);
        CHECK(active_context().debugDraw == published);

        // Shutdown clears the pointer with the drawer, and the bindings stop pointing at it.
        engine.application().shutdown();
        CHECK(engine.context().debugDraw == nullptr);
        CHECK(active_context().debugDraw == nullptr);
    }

    TEST_CASE("debug_draw_engine - a line and a label through the native table reach the frame's debug vertices") {
        // Each subcase starts its own engine: doctest's bookkeeping of a subcase allocates for the rest of the case,
        // which a fixture alive around the subcase would report as a leak.
        const u32 labelVertices = label_vertices();
        REQUIRE(labelVertices > 0);

        SUBCASE("with a camera, both are drawn for the frame they were drawn in") {
            headless_engine engine(draw_options());
            const renderer::debug_draw *drawer = running_drawer(engine);
            if (drawer != nullptr) {
                create_camera(engine);
                CHECK(drawer->stats().lastAppendVertices == 0);
                draw_line_and_label(engine, 0.0f);
                engine.step_frames(1);
                CHECK(drawer->stats().lastAppendVertices == 2 + labelVertices);
                CHECK(drawer->stats().textQueued == 1);
                engine.step_frames(1);
                CHECK(drawer->stats().lastAppendVertices == 0);
            }
        }
        SUBCASE("with a camera, timed ones stay for their duration") {
            headless_engine engine(draw_options());
            const renderer::debug_draw *drawer = running_drawer(engine);
            if (drawer != nullptr) {
                create_camera(engine);
                draw_line_and_label(engine, 0.5f);
                // Recorded first and checked once: an assertion context inside the loop would allocate for good.
                std::array<u32, 3> appended = {};
                for (u32 &vertices : appended) {
                    engine.step_frames(1);
                    vertices = drawer->stats().lastAppendVertices;
                }
                CHECK(appended == std::array<u32, 3>{2 + labelVertices, 2 + labelVertices, 2 + labelVertices});
                engine.step_seconds(1.0);
                CHECK(drawer->stats().lastAppendVertices == 0);
            }
        }
        SUBCASE("without a camera the line is drawn and the label is dropped and counted") {
            headless_engine engine(draw_options());
            const renderer::debug_draw *drawer = running_drawer(engine);
            if (drawer == nullptr) {
                return;
            }
            draw_line_and_label(engine, 0.0f);
            engine.step_frames(1);
            CHECK(drawer->stats().lastAppendVertices == 2);
            CHECK(drawer->stats().textDroppedWithoutView == 1);
        }
    }

    TEST_CASE("debug_draw_engine - debug text faces the main camera, sized by the window's height and UI scale") {
        // The camera looks down -Z at LABEL on the origin, so the label's vertices tell which lens, picture height
        // and UI scale the extraction expanded it for. Each subcase starts its own engine (see the case above).
        const renderer::camera lens = {};
        const f32 windowHeight = static_cast<f32>(WINDOW_HEIGHT);

        SUBCASE("the window's framebuffer height at UI scale 1") {
            headless_engine engine(draw_options());
            if (renderer_running(engine)) {
                size_window(engine);
                create_camera(engine);
                const std::vector<renderer::debug_vertex> expected =
                  expected_label(camera_text_view(CAMERA_EYE, lens, windowHeight, 1.0f));
                REQUIRE_FALSE(expected.empty());
                CHECK(extracted_label(engine) == expected);
            }
        }
        SUBCASE("the UI scale of the window's monitor") {
            headless_engine engine(draw_options());
            if (renderer_running(engine)) {
                size_window(engine);
                engine.window().simulate_monitor_scale(math::vec2(1.5f));
                create_camera(engine);
                CHECK(
                  extracted_label(engine) == expected_label(camera_text_view(CAMERA_EYE, lens, windowHeight, 1.5f))
                );
            }
        }
        SUBCASE("720 pixels while the window has no framebuffer") {
            headless_engine engine(draw_options());
            if (renderer_running(engine)) {
                size_window(engine);
                create_camera(engine);
                engine.window().simulate_minimise(true);
                CHECK(extracted_label(engine) == expected_label(camera_text_view(CAMERA_EYE, lens, 720.0f, 1.0f)));
            }
        }
        SUBCASE("the height of the picture a host shows, instead of the window's") {
            headless_engine engine(draw_options());
            if (renderer_running(engine)) {
                size_window(engine);
                engine.application().set_game_picture({
                  .windowRect = math::rect{math::vec2(10.0f, 20.0f), math::vec2(210.0f, 170.0f)},
                  .pixels = math::uvec2(400, 300),
                });
                create_camera(engine);
                CHECK(extracted_label(engine) == expected_label(camera_text_view(CAMERA_EYE, lens, 300.0f, 1.0f)));
            }
        }
        SUBCASE("the main camera's own lens") {
            headless_engine engine(draw_options());
            if (!renderer_running(engine)) {
                return;
            }
            size_window(engine);
            renderer::camera_component orthographic = {};
            orthographic.cameraData.projection = renderer::projection_type::ORTHOGRAPHIC;
            orthographic.cameraData.orthographicHeight = 4.0f;
            create_camera(engine, CAMERA_EYE, orthographic);
            const renderer::debug_text_view view =
              camera_text_view(CAMERA_EYE, orthographic.cameraData, windowHeight, 1.0f);
            CHECK(extracted_label(engine) == expected_label(view));
        }
    }

    TEST_CASE("debug_draw_engine - debug text faces the camera extraction selects first") {
        // The main camera (isMain) before any other whatever its priority; without one, the highest priority;
        // among equals, the first in world order. The two cameras stand at different distances from the label,
        // so its size tells them apart.
        const math::vec3 nearEye = math::vec3(0.0f, 0.0f, 5.0f);
        const math::vec3 farEye = math::vec3(0.0f, 0.0f, 10.0f);
        renderer::camera_component first = {};
        renderer::camera_component second = {};
        math::vec3 expectedEye = farEye;

        SUBCASE("the main camera, not the first in world order") {
            first.isMain = false;
        }
        SUBCASE("the main camera, not the one of higher priority") {
            first.isMain = false;
            first.priority = 9;
        }
        SUBCASE("without a main camera, the one of highest priority") {
            first.isMain = false;
            second.isMain = false;
            second.priority = 3;
        }
        SUBCASE("among equals, the first in world order") {
            first.isMain = false;
            second.isMain = false;
            expectedEye = nearEye;
        }
        headless_engine engine(draw_options());
        if (!renderer_running(engine)) {
            return;
        }
        size_window(engine);
        create_camera(engine, nearEye, first);
        create_camera(engine, farEye, second);
        const renderer::debug_text_view view =
          camera_text_view(expectedEye, renderer::camera(), static_cast<f32>(WINDOW_HEIGHT), 1.0f);
        const std::vector<renderer::debug_vertex> expected = expected_label(view);
        REQUIRE_FALSE(expected.empty());
        CHECK(extracted_label(engine) == expected);
    }

    TEST_CASE("debug_draw_engine - a C# script's Draw.Line and Draw.Text reach the frame [dotnet]"
      * doctest::timeout(120)) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        const std::filesystem::path assembly = test_scripts_assembly();
        REQUIRE(std::filesystem::is_regular_file(assembly));
        headless_engine_options options = draw_options();
        options.useNullScriptHost = false;
        options.gameAssembly = &assembly;
        headless_engine engine(options);
        if (!renderer_running(engine)) {
            return;
        }
        scripting::script_runtime *runtime = engine.context().scripting;
        REQUIRE(runtime != nullptr);
        REQUIRE(runtime->is_assembly_loaded());
        const renderer::debug_draw &drawer = *engine.context().debugDraw;
        const u32 labelVertices = label_vertices();
        create_camera(engine);

        const core::result<ecs::entity> probeEntity =
          engine.active_scene().create_entity(core::string_id("draw_probe"));
        CONJURE_REQUIRE_OK(probeEntity);
        const core::result<core::json::document> fields = core::json::document::parse(R"({"Label":"-"})");
        REQUIRE(fields.has_value());
        const scripting::script_entry_id probe =
          runtime->add_script(probeEntity.value(), scripting::script_name_hash(DRAW_PROBE), fields.value().root());
        REQUIRE(probe.is_valid());
        // The first frame creates and starts the script; from then on every update draws both.
        engine.step_frames(1);
        for (u32 frame = 0; frame < 3; ++frame) {
            CAPTURE(frame);
            engine.step_frames(1);
            CHECK(drawer.stats().lastAppendVertices == 2 + labelVertices);
        }
        const core::result<core::json::document> collected = runtime->collect_entry_fields(probe);
        REQUIRE(collected.has_value());
        CHECK(collected.value().root()["Updates"].as_i64(-1) >= 3);
        CHECK(drawer.stats().textDroppedWithoutView == 0);
    }
#endif

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER && CONJURE_DISTRIBUTION
    TEST_CASE("debug_draw_engine - Distribution never publishes the drawer and every draw is a silent success") {
        headless_engine engine(draw_options());
        if (!renderer_running(engine)) {
            return;
        }
        CHECK(engine.context().debugDraw == nullptr);
        CHECK(binding_context::from(engine.context()).debugDraw == nullptr);
        create_camera(engine);
        draw_line_and_label(engine, 0.0f);
        draw_line_and_label(engine, 2.0f);
        engine.step_frames(1);
        CHECK(engine.logs().count(core::log_level::WARN) == 0);
    }
#endif

    TEST_CASE("debug_draw_engine - without a renderer nothing is published and every draw is a silent success") {
        headless_engine_options options = draw_options();
        options.enableRenderer = false;
        headless_engine engine(options);
        CHECK_FALSE(engine.renderer_enabled());
        CHECK(engine.context().debugDraw == nullptr);
        scripting_bindings_subsystem *bindings = find_bindings(engine.application());
        REQUIRE(bindings != nullptr);
        CHECK(bindings->context().debugDraw == nullptr);
        draw_line_and_label(engine, 0.0f);
        draw_line_and_label(engine, 2.0f);
        engine.step_frames(1);
    }
}
