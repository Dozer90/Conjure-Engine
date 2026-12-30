#include "conjure/testing/doctest.h"

#include "editor_test_support.h"

#include "engine/subsystems/renderer_components.h"
#include "engine/subsystems/renderer_subsystem.h"

#include "conjure/core/json/document.h"
#include "conjure/core/math.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"
#include "conjure/ecs/world.h"
#include "conjure/editor/editor_context.h"
#include "conjure/engine/application.h"
#include "conjure/renderer/components.h"
#include "conjure/renderer/render_scene.h"
#include "conjure/scene/components.h"
#include "conjure/scene/scene.h"

#include <array>
#include <string>

using namespace conjure;

TEST_SUITE("editor/line_and_trail") {

    TEST_CASE("ribbons - a saved path survives Play and reopening while runtime strokes do not") {
        editor_test::headless_editor editor(editor_test::offscreen_options(editor_test::PROJECT_MSAA_2_JSON));
        const auto id = core::uuid::parse(editor.create_entity("Stroke"));
        REQUIRE(id.has_value());
        const auto owner = [&] {
            const auto found = editor.scene().find_guid(*id);
            REQUIRE_FALSE(found.is_null());
            return found;
        };
        renderer::line_component line = {};
        line.pointCount = 64;
        line.closed = true;
        line.roundEnd = true;
        line.layer = -2;
        for (u32 i = 0; i < line.pointCount; ++i) {
            line.points[i] = math::vec3(1, static_cast<f32>(i), static_cast<f32>(i % 2));
        }
        renderer::trail_component trail = {};
        trail.startWidth = 0.25f;
        trail.roundStart = true;
        trail.lifetime = 3.0f;
        CONJURE_REQUIRE_OK(editor.scene().world().add<renderer::line_component>(owner(), line));
        CONJURE_REQUIRE_OK(editor.scene().world().add<renderer::trail_component>(owner(), trail));
        (void) editor.ok("scene.save_as", core::json::object({{"path", "scenes/stroke.scene.json"}}));
        const std::string path(editor.context().scene_path());
        auto &app = editor.context().engine();
        auto &rendererSystem = CONJURE_REQUIRE_NOT_NULL(engine::renderer_subsystem::find(app.subsystems()));
        renderer::render_scene picture = {};
        const auto draw = [&] {
            engine::render_extract_runner runner(app.context(), rendererSystem);
            runner.run(picture);
        };
        const auto checkSaved = [&] {
            auto &world = editor.scene().world();
            CHECK(CONJURE_REQUIRE_NOT_NULL(world.get<renderer::line_component>(owner())) == line);
            CHECK(CONJURE_REQUIRE_NOT_NULL(world.get<renderer::trail_component>(owner())) == trail);
            draw();
            REQUIRE(picture.ribbons.size() == 1);
            CHECK(picture.ribbons.front().closed);
            REQUIRE(picture.ribbonPoints.size() == 64);
            for (usize i = 0; i < line.points.size(); ++i) {
                CHECK(picture.ribbonPoints[i].position == line.points[i]);
            }
        };
        const std::array live = {math::vec3(0), math::vec3(1, 0, 0), math::vec3(0, 1, 0)};
        (void) editor.ok("play.start");
        checkSaved();
        (void) editor.ok("play.pause");
        CONJURE_REQUIRE_OK(app.set_line_points(owner(), live));
        (void) editor.ok("play.step");
        scene::local_transform moved = {};
        moved.position.x = 1.0f;
        CONJURE_REQUIRE_OK(editor.scene().set_local_transform(owner(), moved));
        (void) editor.ok("play.step");
        draw();
        REQUIRE(picture.ribbons.size() == 2);
        CHECK(picture.ribbons.front().count == 3);
        CHECK(picture.ribbons.back().count == 2);
        (void) editor.ok("play.stop");
        checkSaved();

        // Even an override installed outside Play must not follow a saved GUID through a scene change.
        CONJURE_REQUIRE_OK(app.set_line_points(owner(), live));
        draw();
        REQUIRE(picture.ribbonPoints.size() == 3);
        (void) editor.ok("scene.new", core::json::object({{"name", "Other"}}));
        draw();
        CHECK(picture.ribbons.empty());
        (void) editor.ok("scene.open", core::json::object({{"path", path}}));
        checkSaved();
    }
}
