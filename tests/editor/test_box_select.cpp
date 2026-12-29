#include "conjure/testing/doctest.h"

#include "conjure/testing/approx.h"

#include "editor_test_support.h"

#include "editor/core/box_select.h"

#include "conjure/core/json/document.h"
#include "conjure/core/math.h"
#include "conjure/core/uuid.h"
#include "conjure/editor/editor_camera.h"
#include "conjure/editor/picker.h"
#include "conjure/editor/selection_set.h"
#include "conjure/scene/scene.h"
#include "conjure/editor/undo_stack.h"

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    #include "box_test_support.h"
    #include "conjure/core/image.h"
    #include "conjure/core/string_id.h"
    #include "conjure/ecs/world.h"
    #include "conjure/engine/engine_context.h"
    #include "conjure/renderer/components.h"
    #include "engine/subsystems/renderer_components.h"
#endif

#include <algorithm>
#include <array>
#include <string>
#include <string_view>
#include <vector>

// box_select.h (#381): what a box drawn in the Scene view takes in each style, as the view shows it, what the selection
// becomes, and the command selection.box over a scene, up to a perspective view's Far as a distance. The drag itself:
// ui/panels/test_viewport_panel.cpp.

using namespace conjure;
using namespace conjure::editor;

namespace {

    // A square view of the x and y from -5 to 5, looking down the z axis from 10: (0, 0) of the view is (-5, 5).
    [[nodiscard]] box_view flat_view() {
        const math::mat4 view = glm::lookAt(
          math::vec3(0.0f, 0.0f, 10.0f),
          math::vec3(0.0f),
          math::vec3(0.0f, 1.0f, 0.0f)
        );
        return box_view{.clipFromWorld = glm::orthoRH_ZO(-5.0f, 5.0f, -5.0f, 5.0f, 100.0f, 0.1f) * view};
    }

    // The same eye with a perspective of 90 degrees: at z = 0 it shows the x and y from -10 to 10.
    [[nodiscard]] box_view deep_view() {
        const math::mat4 view = glm::lookAt(
          math::vec3(0.0f, 0.0f, 10.0f),
          math::vec3(0.0f),
          math::vec3(0.0f, 1.0f, 0.0f)
        );
        return box_view{.clipFromWorld = glm::perspectiveRH_ZO(glm::radians(90.0f), 1.0f, 100.0f, 0.1f) * view};
    }

    // A box in the flat view by two corners in the world's x and y.
    [[nodiscard]] box_area area_of(const math::vec2 &from, const math::vec2 &to) {
        const auto seen = [](const math::vec2 &point) {
            return math::vec2((point.x + 5.0f) / 10.0f, (5.0f - point.y) / 10.0f);
        };
        return box_area{seen(from), seen(to)};
    }

    // An entity whose bounds reach 'half' to each side of its origin, turned by 'degrees' about z.
    [[nodiscard]] box_candidate candidate(
      u8 seed,
      const math::vec3 &origin,
      const math::vec3 &half,
      f32 degrees = 0.0f
    ) {
        box_candidate made = {.guid = core::uuid(seed, seed), .origin = origin};
        const math::mat4 turn = glm::rotate(math::mat4(1.0f), glm::radians(degrees), math::vec3(0.0f, 0.0f, 1.0f));
        for (u32 corner = 0; corner < 8; ++corner) {
            const math::vec3 offset(
              (corner & 1u) != 0 ? half.x : -half.x,
              (corner & 2u) != 0 ? half.y : -half.y,
              (corner & 4u) != 0 ? half.z : -half.z
            );
            made.corners[corner] = origin + math::vec3(turn * math::vec4(offset, 0.0f));
        }
        return made;
    }

    // The styles that take the candidate, as letters: I, O, E.
    [[nodiscard]] std::string styles_of(const box_candidate &target, const box_view &view, const box_area &area) {
        std::string taken = {};
        taken += box_takes(target, view, area, box_selection::INTERSECT) ? "I" : "";
        taken += box_takes(target, view, area, box_selection::ORIGIN) ? "O" : "";
        taken += box_takes(target, view, area, box_selection::ENCOMPASS) ? "E" : "";
        return taken;
    }

    [[nodiscard]] core::json::document corners(f32 left, f32 top, f32 right, f32 bottom) {
        return core::json::object({
          {"from", core::json::array({left, top})},
          {"to", core::json::array({right, bottom})},
        });
    }

    // A sprite of 'size' at a place, by its guid.
    [[nodiscard]] std::string add_sprite(
      editor_test::headless_editor &editor,
      std::string_view name,
      const math::vec3 &position,
      const math::vec2 &size
    ) {
        const std::string guid = editor.create_entity(name);
        (void) editor.ok("entity.set_transform", core::json::object({
          {"entity", guid},
          {"position", core::json::array({position.x, position.y, position.z})},
        }));
        (void) editor.ok("component.add", core::json::object({
          {"entity", guid},
          {"type", "sprite"},
          {"value", core::json::object({{"size", core::json::array({size.x, size.y})}})},
        }));
        return guid;
    }

    [[nodiscard]] std::vector<std::string> picked(const core::json::document &answer) {
        std::vector<std::string> guids = {};
        for (const core::json::value guid : answer.root()["picked"]) {
            guids.emplace_back(guid.as_string());
        }
        std::sort(guids.begin(), guids.end());
        return guids;
    }

    [[nodiscard]] std::vector<std::string> sorted(std::vector<std::string> guids) {
        std::sort(guids.begin(), guids.end());
        return guids;
    }
}

TEST_SUITE("editor/box_select") {

    TEST_CASE("box_takes - what a box touches, holds the origin of, and holds whole") {
        const box_view view = flat_view();
        const box_area area = area_of(math::vec2(-2.0f, 2.0f), math::vec2(2.0f, -2.0f));
        const math::vec3 small(0.5f);
        CHECK(styles_of(candidate(1, math::vec3(0.0f), small), view, area) == "IOE");
        CHECK(styles_of(candidate(2, math::vec3(1.8f, 0.0f, 0.0f), small), view, area) == "IO");
        CHECK(styles_of(candidate(3, math::vec3(2.3f, 0.0f, 0.0f), small), view, area) == "I");
        CHECK(styles_of(candidate(4, math::vec3(3.0f, 0.0f, 0.0f), small), view, area).empty());
        // A tall thing that stands across the box, and one as large as the box and larger than it.
        CHECK(styles_of(candidate(5, math::vec3(1.0f, 0.0f, 0.0f), math::vec3(0.2f, 4.0f, 0.2f)), view, area) == "IO");
        // Drawn from any corner, the box is the same.
        const box_area turned = area_of(math::vec2(2.0f, -2.0f), math::vec2(-2.0f, 2.0f));
        CHECK(styles_of(candidate(1, math::vec3(0.0f), small), view, turned) == "IOE");
    }

    TEST_CASE("box_takes - what fills all of the box is not touched, so a background stays out") {
        const box_view view = flat_view();
        const box_candidate background = candidate(1, math::vec3(0.0f), math::vec3(4.0f, 4.0f, 0.1f));
        CHECK(styles_of(background, view, area_of(math::vec2(-2.0f, 2.0f), math::vec2(2.0f, -2.0f))) == "O");
        CHECK(styles_of(background, view, area_of(math::vec2(1.0f, 2.0f), math::vec2(2.0f, 1.0f))).empty());
        // Across its edge it is touched.
        CHECK(styles_of(background, view, area_of(math::vec2(3.0f, 2.0f), math::vec2(4.5f, 1.0f))) == "I");
    }

    TEST_CASE("box_takes - the bounds turn with the entity, so the corner of an upright box around them is empty") {
        const box_view view = flat_view();
        // Turned by 45 degrees its points are 1.41 from the middle, and the upright box around it has a corner at
        // (1.41, 1.41).
        const box_candidate turned = candidate(1, math::vec3(0.0f), math::vec3(1.0f, 1.0f, 0.1f), 45.0f);
        CHECK(styles_of(turned, view, area_of(math::vec2(1.0f, 1.4f), math::vec2(2.0f, 1.0f))).empty());
        CHECK(styles_of(turned, view, area_of(math::vec2(1.0f, 0.2f), math::vec2(2.0f, -0.2f))) == "I");
        CHECK(styles_of(turned, view, area_of(math::vec2(-1.3f, 1.3f), math::vec2(1.3f, -1.3f))) == "IO");
        CHECK(styles_of(turned, view, area_of(math::vec2(-1.5f, 1.5f), math::vec2(1.5f, -1.5f))) == "IOE");
    }

    TEST_CASE("box_takes - bounds seen end on are a line, which a box beside it does not touch") {
        const box_view view = flat_view();
        const box_candidate line = candidate(1, math::vec3(0.0f), math::vec3(0.0f, 1.0f, 1.0f));
        CHECK(styles_of(line, view, area_of(math::vec2(-1.0f, 0.5f), math::vec2(1.0f, -0.5f))) == "IO");
        CHECK(styles_of(line, view, area_of(math::vec2(0.5f, 0.5f), math::vec2(1.0f, -0.5f))).empty());
        const box_candidate slanted = candidate(2, math::vec3(0.0f), math::vec3(0.0f, 2.0f, 1.0f), 45.0f);
        // Within the line's own bounds, once on either side of it.
        CHECK(styles_of(slanted, view, area_of(math::vec2(0.5f, 1.2f), math::vec2(1.0f, 0.6f))).empty());
        CHECK(styles_of(slanted, view, area_of(math::vec2(-1.0f, -0.6f), math::vec2(-0.5f, -1.2f))).empty());
        CHECK(styles_of(slanted, view, area_of(math::vec2(-1.0f, 1.2f), math::vec2(-0.5f, 0.6f))) == "I");
    }

    TEST_CASE("box_takes - in perspective nothing behind the eye counts, and what reaches past it counts as seen") {
        const box_view view = deep_view();
        const box_area whole = {math::vec2(0.0f), math::vec2(1.0f)};
        CHECK(styles_of(candidate(1, math::vec3(0.0f), math::vec3(1.0f)), view, whole) == "IOE");
        CHECK(styles_of(candidate(2, math::vec3(0.0f, 0.0f, 20.0f), math::vec3(1.0f)), view, whole).empty());
        // A long wall beside the eye, from far in front of it to behind it: a part of it is seen at the right.
        const box_candidate wall = candidate(3, math::vec3(4.0f, 0.0f, 5.0f), math::vec3(0.1f, 1.0f, 15.0f));
        const box_area right = {math::vec2(0.7f, 0.3f), math::vec2(0.95f, 0.7f)};
        const box_area left = {math::vec2(0.05f, 0.3f), math::vec2(0.3f, 0.7f)};
        CHECK(box_takes(wall, view, right, box_selection::INTERSECT));
        CHECK_FALSE(box_takes(wall, view, left, box_selection::INTERSECT));
        CHECK_FALSE(box_takes(wall, view, whole, box_selection::ENCOMPASS));
        // Past the far plane nothing is drawn.
        CHECK(styles_of(candidate(4, math::vec3(0.0f, 0.0f, -200.0f), math::vec3(1.0f)), view, whole).empty());
    }

    TEST_CASE("box_takes - a camera or a light is taken at any depth of an orthographic view, never behind an eye") {
        const box_area area = area_of(math::vec2(-2.0f, 2.0f), math::vec2(2.0f, -2.0f));
        // As far out as the view's own eye, where the near plane cuts it, and behind it.
        for (const f32 depth : {10.0f, 20.0f}) {
            CAPTURE(depth);
            box_candidate mark = candidate(1, math::vec3(0.0f, 0.0f, depth), math::vec3(0.5f));
            CHECK_FALSE(box_takes(mark, flat_view(), area, box_selection::ENCOMPASS));
            mark.drawn = false;
            CHECK(styles_of(mark, flat_view(), area) == "IOE");
            const box_area whole = {math::vec2(0.0f), math::vec2(1.0f)};
            CHECK_FALSE(box_takes(mark, deep_view(), whole, box_selection::ORIGIN));
            CHECK_FALSE(box_takes(mark, deep_view(), whole, box_selection::ENCOMPASS));
        }
    }

    TEST_CASE("box_select - visible centres join the geometry once before Shift or Ctrl") {
        const std::array shapes = {candidate(1, math::vec3(0.0f), math::vec3(0.1f))};
        const core::uuid geometry = shapes.front().guid;
        const core::uuid extra(2, 2);
        const std::array marks = {
          scene_mark{.guid = geometry, .uv = math::vec2(0.5f)},
          scene_mark{.guid = extra, .uv = math::vec2(0.4f)},
          scene_mark{.guid = core::uuid(3, 3), .uv = math::vec2(0.7f)},
        };
        const box_area area{math::vec2(0.4f), math::vec2(0.6f)};
        const auto taken = box_select(shapes, flat_view(), area, box_selection::ENCOMPASS, marks);
        CHECK(taken == std::vector{geometry, extra});
        selection_set selection = {};
        selection.set(std::array{geometry});
        CHECK(selection_after_box(selection, taken, box_mode::TOGGLE) == std::vector{extra});
        CHECK(selection_after_box(selection, taken, box_mode::ADD) == std::vector{extra, geometry});
    }

    TEST_CASE("box_select - the one nearest to where the box began comes last") {
        const box_view view = flat_view();
        const math::vec3 small(0.2f);
        const std::array<box_candidate, 4> candidates = {
            candidate(1, math::vec3(-1.0f, 1.0f, 0.0f), small),
            candidate(2, math::vec3(1.0f, -1.0f, 0.0f), small),
            candidate(3, math::vec3(0.0f), small),
            candidate(4, math::vec3(4.5f, 0.0f, 0.0f), small),
        };
        const auto select = [&](const math::vec2 &from, const math::vec2 &to) {
            return box_select(candidates, view, area_of(from, to), box_selection::ENCOMPASS);
        };
        const core::uuid first = candidates[0].guid;
        const core::uuid second = candidates[1].guid;
        const core::uuid middle = candidates[2].guid;
        CHECK(select(math::vec2(-2.0f, 2.0f), math::vec2(2.0f, -2.0f)) == std::vector{second, middle, first});
        CHECK(select(math::vec2(2.0f, -2.0f), math::vec2(-2.0f, 2.0f)) == std::vector{first, middle, second});
        CHECK(select(math::vec2(3.0f, 3.0f), math::vec2(4.0f, 2.0f)).empty());
    }

    TEST_CASE("selection_after_box - replaces, adds and switches, and keeps the active entity where it stays") {
        const std::array<core::uuid, 4> ids = {core::uuid(1, 1), core::uuid(2, 2), core::uuid(3, 3), core::uuid(4, 4)};
        const auto after = [&ids](std::vector<core::uuid> before, std::vector<core::uuid> taken, box_mode mode) {
            selection_set selection = {};
            selection.set(before);
            const std::vector<core::uuid> list = selection_after_box(selection, taken, mode);
            // The preview outlines the list as it is: no guid stands in it twice.
            std::vector<core::uuid> once = list;
            std::sort(once.begin(), once.end());
            CHECK(std::adjacent_find(once.begin(), once.end()) == once.end());
            selection.set(list);
            std::string text = {};
            for (usize index = 0; index < ids.size(); ++index) {
                text += selection.contains(ids[index]) ? std::to_string(index + 1) : "";
                text += !selection.empty() && selection.primary() == ids[index] ? "*" : "";
            }
            return text;
        };
        const std::vector<core::uuid> before = {ids[1], ids[0]};        // 1 is active
        CHECK(after(before, {ids[2], ids[3]}, box_mode::REPLACE) == "34*");
        CHECK(after(before, {ids[0], ids[3]}, box_mode::REPLACE) == "1*4");
        CHECK(after(before, {}, box_mode::REPLACE).empty());
        CHECK(after(before, {ids[2], ids[3]}, box_mode::ADD) == "1*234");
        CHECK(after(before, {}, box_mode::ADD) == "1*2");
        CHECK(after({}, {ids[2], ids[1]}, box_mode::ADD) == "2*3");
        CHECK(after(before, {ids[1], ids[2]}, box_mode::TOGGLE) == "1*3");
        CHECK(after(before, {ids[2], ids[0]}, box_mode::TOGGLE) == "23*");
        CHECK(after(before, {ids[0], ids[1]}, box_mode::TOGGLE).empty());
        // The active one switched off and nothing in: the lowest of the rest, as after a click that takes it away.
        CHECK(after({ids[1], ids[2], ids[0]}, {ids[0]}, box_mode::TOGGLE) == "2*3");
        CHECK(after({ids[0], ids[2], ids[1]}, {ids[0]}, box_mode::TOGGLE) == "2*3");
    }

    TEST_CASE("box_mode - names round trip") {
        for (const box_mode mode : {box_mode::REPLACE, box_mode::ADD, box_mode::TOGGLE}) {
            CHECK(parse_box_mode(to_string(mode)) == mode);
        }
        CHECK_FALSE(parse_box_mode("remove").has_value());
        CHECK(to_string(static_cast<box_mode>(9)).empty());
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    TEST_CASE("gather_box_candidates - what a click can pick, its bounds turned with it") {
        editor_test::headless_editor editor = {};
        const std::string turned = add_sprite(editor, "Turned", math::vec3(3.0f, 0.0f, 0.0f), math::vec2(2.0f, 2.0f));
        (void) editor.ok("entity.set_transform", core::json::object({
          {"entity", turned},
          {"rotation", core::json::array({0.0f, 0.0f, 45.0f})},
        }));
        const std::string off = add_sprite(editor, "Off", math::vec3(0.0f), math::vec2(1.0f));
        (void) editor.ok("entity.set_enabled", core::json::object({{"entity", off}, {"enabled", false}}));
        (void) editor.create_entity("Group");       // nothing drawn or framed
        editor.pump(2);
        const std::vector<box_candidate> found = gather_box_candidates(editor.scene());
        const auto entry = std::find_if(found.begin(), found.end(), [&turned](const box_candidate &candidate) {
            return candidate.guid.to_string() == turned;
        });
        REQUIRE(entry != found.end());
        CHECK(std::none_of(found.begin(), found.end(), [&off](const box_candidate &candidate) {
            return candidate.guid.to_string() == off;
        }));
        CONJURE_CHECK_APPROX(entry->origin, math::vec3(3.0f, 0.0f, 0.0f));
        // A corner of the square lies on its x axis: at 1.41 from the middle, not at the upright box's corner.
        f32 right = 0.0f;
        f32 height = 0.0f;
        for (const math::vec3 &corner : entry->corners) {
            if (corner.x > right) {
                right = corner.x;
                height = corner.y;
            }
        }
        CHECK(right == doctest::Approx(3.0f + 1.41421f).epsilon(0.001));
        CHECK(height == doctest::Approx(0.0f).epsilon(0.001));
    }

    TEST_CASE("selection.box - precise only refines intersect and validates before changing the selection") {
        editor_test::headless_editor editor = {};
        const auto id = add_sprite(editor, "Glass", math::vec3(0.0f), math::vec2(2.0f));
        const auto entity = editor.scene().find_guid(*core::uuid::parse(id));
        const auto ids = pick_component_ids(editor.scene());
        auto *sprite = static_cast<renderer::sprite_component *>(editor.context().world().get_raw(
          entity, ids.sprite, true
        ));
        REQUIRE(sprite != nullptr);
        sprite->colour.a = 0.0f;
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
        (void) editor.ok("view.set_camera", core::json::object({
          {"position", core::json::array({0, 0, 10})}, {"target", core::json::array({0, 0, 0})},
        }));
        editor.pump(2);
        auto args = corners(0.25f, 0.25f, 0.51f, 0.75f);
        args.set("style", "intersect");
        const auto ordinary = editor.ok("selection.box", args);
        CHECK_FALSE(ordinary.root()["precise"].as_bool(true));
        CHECK(picked(ordinary) == sorted({id}));
        (void) editor.ok("editor.preferences.set", core::json::object({{"preciseIntersect", true}}));
        const auto refined = editor.ok("selection.box", args);
        CHECK(refined.root()["precise"].as_bool());
        CHECK(refined.root()["candidates"].as_u64() == 1);
        CHECK(picked(refined).empty());
        args.set("precise", false);
        CHECK(picked(editor.ok("selection.box", args)) == sorted({id}));
        args.set("precise", true);
        args.set("style", "encompass");
        CHECK_FALSE(editor.ok("selection.box", args).root()["precise"].as_bool(true));
        args.set("style", "origin");
        const auto origin = editor.ok("selection.box", args);
        CHECK_FALSE(origin.root()["precise"].as_bool(true));
        CHECK(picked(origin) == sorted({id}));
        args.set("style", "intersect");
        for (const auto height : {0, 16385}) {
            args.set("viewportHeight", height);
            CHECK(editor.fail("selection.box", args) == protocol_error_code::INVALID_ARGS);
        }
        args.set("viewportHeight", 720);
        args.set("aspect", 1.0e20);
        CHECK(editor.fail("selection.box", args) == protocol_error_code::INVALID_ARGS);
        args.set("aspect", 1.0f);
        args.set("precise", "yes");
        CHECK(editor.fail("selection.box", args) == protocol_error_code::INVALID_ARGS);
        CHECK(editor.context().selection().primary().to_string() == id);
    }

    TEST_CASE("view.pick - screen pictures use painter order before world geometry and never intercept a ray") {
        editor_test::headless_editor editor = {};
        editor.context().set_viewport_aspect(1.0f);
        editor.context().set_viewport_height(400);
        editor.context().camera().set_look_at(math::vec3(0, 0, 10), math::vec3(0));
        const auto wall = add_sprite(editor, "Wall", math::vec3(0), math::vec2(50));
        const auto a = add_sprite(editor, "First", math::vec3(200, 200, 30), math::vec2(30));
        const auto b = add_sprite(editor, "Second", math::vec3(200, 200, 15), math::vec2(30));
        const auto paint = [&](const std::string &guid, i16 layer, i16 order) {
            const auto entity = editor.scene().find_guid(*core::uuid::parse(guid));
            auto &sprite = CONJURE_REQUIRE_NOT_NULL(editor.context().world().get<renderer::sprite_component>(entity));
            sprite.space = renderer::sprite_space::SCREEN;
            sprite.layer = layer;
            sprite.order = order;
        };
        paint(a, 0, 1);
        paint(b, 0, 0);
        const auto centre = core::json::object({{"x", 0.5f}, {"y", 0.5f}});
        const auto hit = editor.ok("view.pick", centre);
        CHECK(hit.root()["guid"].as_string() == a);
        CHECK(hit.root()["distance"].as_f64(-1.0) == 0.0);
        CHECK(hit.root()["normal"][1].as_f64(-1.0) == 0.0);
        paint(b, 0, 1);
        CHECK(editor.ok("view.pick", centre).root()["guid"].as_string() == b);
        paint(a, 1, -5);
        CHECK(editor.ok("view.pick", centre).root()["guid"].as_string() == a);
        CHECK(editor.ok("view.pick", core::json::object({{"mode", "bounds"}})).root()["guid"].as_string() == a);
        (void) editor.ok("component.set_enabled", core::json::object({
          {"entity", a}, {"type", "sprite"}, {"enabled", false},
        }));
        CHECK(editor.ok("view.pick", centre).root()["guid"].as_string() == b);
        (void) editor.ok("entity.set_enabled", core::json::object({{"entity", b}, {"enabled", false}}));
        CHECK(editor.ok("view.pick", centre).root()["guid"].as_string() == wall);
        (void) editor.ok("entity.set_enabled", core::json::object({{"entity", b}, {"enabled", true}}));
        auto ray = core::json::object({
          {"origin", core::json::array({200, 200, 40})}, {"direction", core::json::array({0, 0, -1})},
        });
        CHECK_FALSE(editor.ok("view.pick", ray).root()["hit"].as_bool());
        ray.set("mode", "bounds");
        CHECK_FALSE(editor.ok("view.pick", ray).root()["hit"].as_bool());
        (void) editor.ok("component.add", core::json::object({{"entity", b}, {"type", "camera"}}));
        ray.set("mode", "mesh");
        CHECK(editor.ok("view.pick", ray).root()["guid"].as_string() == b);
        (void) editor.ok("component.remove", core::json::object({{"entity", b}, {"type", "camera"}}));
        (void) editor.ok("component.add", core::json::object({{"entity", b}, {"type", "mesh_renderer"}}));
        CHECK(editor.ok("view.pick", ray).root()["guid"].as_string() == b);
        CHECK(editor.ok("view.pick", centre).root()["guid"].as_string() == b);
    }

    TEST_CASE("selection.box - screen origin and edges follow the pixel rectangle even beside a mesh") {
        editor_test::headless_editor editor = {};
        const auto id = add_sprite(editor, "Badge", math::vec3(150, 80, 0), math::vec2(60, 20));
        const auto entity = editor.scene().find_guid(*core::uuid::parse(id));
        auto &sprite = CONJURE_REQUIRE_NOT_NULL(editor.context().world().get<renderer::sprite_component>(entity));
        sprite.space = renderer::sprite_space::SCREEN;
        (void) editor.ok("entity.set_transform", core::json::object({
          {"entity", id}, {"rotation", core::json::array({0, 0, 90})},
        }));
        editor.context().set_viewport_aspect(1.0f);
        editor.context().set_viewport_height(200);
        // The rotated rectangle spans (140,50) to (160,110), independent of the world camera.
        editor.context().camera().set_look_at(math::vec3(150, 80, 10), math::vec3(150, 80, 0));
        const auto click = core::json::object({{"x", 0.75f}, {"y", 0.27f}});
        CHECK(editor.ok("view.pick", click).root()["guid"].as_string() == id);
        CHECK_FALSE(editor.ok("view.pick", core::json::object({{"x", 0.5f}, {"y", 0.5f}})).root()["hit"].as_bool());
        auto origin = corners(0.73f, 0.38f, 0.77f, 0.42f);
        origin.set("style", "origin");
        auto edge = corners(0.72f, 0.22f, 0.78f, 0.28f);
        edge.set("style", "intersect");
        edge.set("precise", false);
        auto whole = corners(0.69f, 0.24f, 0.81f, 0.56f);
        whole.set("style", "encompass");
        auto world = corners(0.47f, 0.47f, 0.53f, 0.53f);
        world.set("style", "origin");
        CHECK(picked(editor.ok("selection.box", world)).empty());
        CHECK(picked(editor.ok("selection.box", origin)) == sorted({id}));
        CHECK(picked(editor.ok("selection.box", edge)) == sorted({id}));
        CHECK(picked(editor.ok("selection.box", whole)) == sorted({id}));
        whole.set("viewportHeight", 400);
        CHECK(picked(editor.ok("selection.box", whole)).empty());
        origin.set("style", "encompass");
        CHECK(picked(editor.ok("selection.box", origin)).empty());
        (void) editor.ok("component.add", core::json::object({{"entity", id}, {"type", "mesh_renderer"}}));
        CHECK(picked(editor.ok("selection.box", world)) == sorted({id}));
        CHECK(picked(editor.ok("selection.box", edge)) == sorted({id}));
        auto both = corners(0.0f, 0.0f, 1.0f, 1.0f);
        both.set("style", "origin");
        CHECK(picked(editor.ok("selection.box", both)) == sorted({id}));
    }

    TEST_CASE("selection.box - precise screen pictures use the requested extent or the headless default") {
        editor_test::headless_editor editor = {};
        const auto id = add_sprite(editor, "Badge", math::vec3(360, 180, 10), math::vec2(80));
        const auto entity = editor.scene().find_guid(*core::uuid::parse(id));
        const auto ids = pick_component_ids(editor.scene());
        auto *sprite = static_cast<renderer::sprite_component *>(editor.context().world().get_raw(
          entity, ids.sprite, true
        ));
        REQUIRE(sprite != nullptr);
        sprite->space = renderer::sprite_space::SCREEN;
        auto args = corners(0.49f, 0.18f, 0.55f, 0.32f);
        args.set("style", "intersect");
        args.set("precise", true);
        args.set("aspect", 1.0f);
        CHECK(picked(editor.ok("selection.box", args)) == sorted({id}));
        args.set("viewportHeight", 360);
        CHECK(picked(editor.ok("selection.box", args)).empty());
        args.set("viewportHeight", 720);
        args.set("aspect", 2.0f);
        CHECK(picked(editor.ok("selection.box", args)).empty());
        args.set("aspect", 1.0f);
        CHECK(picked(editor.ok("selection.box", args)) == sorted({id}));
    }

    TEST_CASE("selection.box - the reflected strip crosses the high left edge in both modes") {
        editor_test::headless_editor editor = {};
        const auto strip = testing::mirrored_strip(editor);
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
        editor.pump(2);
        // In a ten metre square view the first box crosses (-0.5, 1.5), the second crosses only the
        // diagonal that multiplying the rotation and scale separately would have produced.
        for (bool precise : {false, true}) {
            CAPTURE(precise);
            auto area = corners(0.43f, 0.33f, 0.47f, 0.37f);
            area.set("aspect", 1.0f);
            area.set("style", "intersect");
            area.set("precise", precise);
            const auto answer = editor.ok("selection.box", area);
            CHECK(answer.root()["precise"].as_bool(!precise) == precise);
            CHECK(picked(answer) == sorted({strip}));
            auto beside = corners(0.53f, 0.43f, 0.57f, 0.47f);
            beside.set("aspect", 1.0f);
            beside.set("style", "intersect");
            beside.set("precise", precise);
            CHECK(picked(editor.ok("selection.box", beside)).empty());
        }
    }

    TEST_CASE("selection.box - a mixed child uses its own sprite under rotated nonuniform ancestry") {
        editor_test::headless_editor editor = {};
        const auto root = editor.create_entity("Wide");
        const auto parent = editor.create_entity("Turn");
        const auto id = add_sprite(editor, "Mixed", math::vec3(20, -20, 0), math::vec2(4));
        (void) editor.ok("component.add", core::json::object({{"entity", id}, {"type", "mesh_renderer"}}));
        (void) editor.ok("entity.set_transform", core::json::object({
          {"entity", root}, {"scale", core::json::array({2, 1, 1})},
        }));
        (void) editor.ok("entity.set_transform", core::json::object({
          {"entity", parent}, {"rotation", core::json::array({0, 0, 90})},
        }));
        (void) editor.ok("entity.set_parent", core::json::object({
          {"entity", parent}, {"parent", root}, {"keepWorld", false},
        }));
        (void) editor.ok("entity.set_parent", core::json::object({
          {"entity", id}, {"parent", parent}, {"keepWorld", false},
        }));
        const auto entity = editor.scene().find_guid(*core::uuid::parse(id));
        const auto ids = pick_component_ids(editor.scene());
        auto *sprite = static_cast<renderer::sprite_component *>(editor.context().world().get_raw(
          entity, ids.sprite, true
        ));
        REQUIRE(sprite != nullptr);
        sprite->space = renderer::sprite_space::SCREEN;
        // The mesh is absent. The picture reaches from (36,18) to (44,22) in target pixels.
        auto args = corners(0.35f, 0.17f, 0.39f, 0.23f);
        args.set("style", "intersect");
        args.set("precise", true);
        args.set("aspect", 1.0f);
        args.set("viewportHeight", 100);
        CHECK(picked(editor.ok("selection.box", args)) == sorted({id}));
        (void) editor.ok("entity.set_enabled", core::json::object({{"entity", root}, {"enabled", false}}));
        CHECK(picked(editor.ok("selection.box", args)).empty());
    }

    TEST_CASE("selection.box - precise intersect takes camera and light boxes with Icons off") {
        editor_test::headless_editor editor = {};
        const auto camera = editor.create_entity("Camera");
        const auto light = editor.create_entity("Light");
        (void) editor.ok("component.add", core::json::object({{"entity", camera}, {"type", "camera"}}));
        (void) editor.ok("component.add", core::json::object({{"entity", light}, {"type", "light"}}));
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
        editor.pump(2);
        editor.context().debug_draw().icons = false;

        // Cross the right edge of both fixed boxes without taking either origin.
        auto edge = corners(0.501f, 0.4f, 0.9f, 0.6f);
        edge.set("aspect", 1.0f);
        edge.set("style", "intersect");
        edge.set("precise", false);
        REQUIRE(picked(editor.ok("selection.box", edge)) == sorted({camera, light}));
        edge.set("precise", true);
        CHECK(picked(editor.ok("selection.box", edge)) == sorted({camera, light}));

        // A box completely inside the fixed bounds needs a visible mark instead.
        auto inside = corners(0.495f, 0.495f, 0.505f, 0.505f);
        inside.set("aspect", 1.0f);
        inside.set("style", "intersect");
        inside.set("precise", true);
        CHECK(picked(editor.ok("selection.box", inside)).empty());
        editor.context().debug_draw().icons = true;
        CHECK(picked(editor.ok("selection.box", inside)) == sorted({camera, light}));

        // A camera with a drawable still uses its pixels. A miss must stay a miss.
        editor.context().debug_draw().icons = false;
        (void) editor.ok("component.add", core::json::object({
          {"entity", camera}, {"type", "sprite"},
          {"value", core::json::object({{"size", core::json::array({1, 1})}})},
        }));
        (void) editor.ok("component.set", core::json::object({
          {"entity", camera}, {"path", "sprite.colour"}, {"value", core::json::array({1, 1, 1, 0})},
        }));
        CHECK(picked(editor.ok("selection.box", edge)) == sorted({light}));
    }

    TEST_CASE("selection.box - candidates count projected icons once in both intersect modes") {
        editor_test::headless_editor editor = {};
        const auto both = add_sprite(editor, "Marked", math::vec3(0.0f), math::vec2(1.0f));
        (void) editor.ok("component.add", core::json::object({{"entity", both}, {"type", "camera"}}));
        const auto mark = editor.create_entity("Inactive");
        (void) editor.ok("component.add", core::json::object({{"entity", mark}, {"type", "light"}}));
        (void) editor.ok("entity.set_enabled", core::json::object({{"entity", mark}, {"enabled", false}}));
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
        editor.pump(2);
        editor.context().debug_draw().icons = true;
        auto args = corners(0.25f, 0.25f, 0.75f, 0.75f);
        args.set("style", "intersect");
        for (const bool visible : {true, false}) {
            CAPTURE(visible);
            const f32 x = visible ? 0.0f : 10000.0f;
            (void) editor.ok("entity.set_transform", core::json::object({
              {"entity", mark}, {"position", core::json::array({x, 0, 0})},
            }));
            for (const bool precise : {false, true}) {
                CAPTURE(precise);
                args.set("precise", precise);
                const auto answer = editor.ok("selection.box", args);
                CHECK(answer.root()["candidates"].as_u64() == (visible ? 2u : 1u));
                CHECK(picked(answer) == (visible ? sorted({both, mark}) : sorted({both})));
            }
        }
    }

    TEST_CASE("selection.box - a world icon joins a tiny box only from four pixels up") {
        editor_test::headless_editor editor = {};
        const auto camera = editor.create_entity("Camera");
        (void) editor.ok("component.add", core::json::object({{"entity", camera}, {"type", "camera"}}));
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
        editor.context().camera().set_orthographic_height(16.0f);
        editor.context().user_settings().sameSizeIcons = false;
        editor.pump(2);
        auto args = corners(0.495f, 0.495f, 0.505f, 0.505f);
        args.set("style", "intersect");
        args.set("aspect", 1.0f);
        args.set("viewportHeight", 128);
        for (const bool precise : {false, true}) {
            CAPTURE(precise);
            args.set("precise", precise);
            editor.context().user_settings().sceneIconSize = 99;
            CHECK(picked(editor.ok("selection.box", args)).empty());
            editor.context().user_settings().sceneIconSize = 100;
            CHECK(picked(editor.ok("selection.box", args)) == sorted({camera}));
        }
    }

    TEST_CASE("selection.box - ordinary styles count the centre of a shown camera icon") {
        editor_test::headless_editor editor = {};
        const auto camera = editor.create_entity("Camera");
        (void) editor.ok("component.add", core::json::object({{"entity", camera}, {"type", "camera"}}));
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
        editor.pump(2);
        // The camera's one-metre pick box surrounds the drag. Only the mark fits.
        auto args = corners(0.495f, 0.495f, 0.505f, 0.505f);
        args.set("aspect", 1.0f);
        args.set("precise", false);
        for (const std::string_view style : {"encompass", "intersect"}) {
            CAPTURE(style);
            args.set("style", style);
            editor.context().debug_draw().icons = false;
            CHECK(picked(editor.ok("selection.box", args)).empty());
            editor.context().debug_draw().icons = true;
            const auto result = editor.ok("selection.box", args);
            CHECK(picked(result) == sorted({camera}));
            CHECK(result.root()["candidates"].as_u64() == 1);
        }
    }

#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
    TEST_CASE("selection.box - shown sound marks count in every ordinary style") {
        editor_test::headless_editor editor = {};
        const auto sound = editor.create_entity("Sound");
        (void) editor.ok("component.add", core::json::object({
          {"entity", sound}, {"type", "conjure.audio.audio_source"},
        }));
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
        editor.pump(2);
        auto args = corners(0.4f, 0.4f, 0.6f, 0.6f);
        for (const std::string_view style : {"encompass", "origin", "intersect"}) {
            CAPTURE(style);
            args.set("style", style);
            editor.context().debug_draw().icons = true;
            const auto result = editor.ok("selection.box", args);
            CHECK(picked(result) == sorted({sound}));
            CHECK(result.root()["candidates"].as_u64() == 1);
            editor.context().debug_draw().icons = false;
            CHECK(picked(editor.ok("selection.box", args)).empty());
        }
    }
#endif

    TEST_CASE("selection.box - many precise targets keep their first equal-distance hit across job ranges") {
        editor_test::headless_editor editor = {};
        std::vector<std::string> expected = {};
        for (u32 i = 0; i < 256; ++i) {
            const bool inside = (i % 2) == 0;
            const auto guid = add_sprite(editor, "Tile", math::vec3(inside ? 0.0f : 20.0f, 0, 0), math::vec2(1));
            if (inside) {
                expected.push_back(guid);
            }
        }
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
        editor.pump(2);
        auto args = corners(0.2f, 0.3f, 0.51f, 0.7f);
        args.set("precise", true);
        args.set("style", "intersect");
        const auto result = editor.ok("selection.box", args);
        CHECK(result.root()["primary"].as_string() == expected.front());
        CHECK(picked(result) == sorted(expected));
    }

    TEST_CASE("selection.box - precise Intersect uses the synced sprite frame even after Stop") {
        editor_test::headless_editor editor = {};
        core::image image(2, 2);
        for (u32 y = 0; y < 2; ++y) {
            image.set_pixel(0, y, core::rgba8{255, 255, 255, 0});
            image.set_pixel(1, y, core::rgba8{255, 255, 255, 255});
        }
        const auto png = image.encode_png();
        CONJURE_REQUIRE_OK(png);
        CONJURE_REQUIRE_OK(editor.context().filesystem().write_file("assets://Flash.png", png.value()));
        const auto clip = core::json::object({{"name", "Blink"}, {"first", 2}, {"last", 2}});
        const auto sheet = core::json::object({
          {"x", 2}, {"names", core::json::array({"Blank", "Bright"})}, {"clips", core::json::array({clip})},
        });
        const auto settings = core::json::object({{"filter", "point"}, {"spriteSheet", sheet}});
        const auto imported = editor.ok("asset.import", core::json::object({
          {"source", "Flash.png"}, {"options", settings},
        }));
        const auto id = core::uuid::parse(imported.root()["uuid"].as_string());
        REQUIRE(id.has_value());
        auto &context = editor.context().engine_context();
        const auto loaded = CONJURE_REQUIRE_NOT_NULL(context.assets).load_blocking(
          *id, assets::blocking_load_warning::EXPECTED
        );
        CONJURE_REQUIRE_OK(loaded);
        const auto created = editor.ok("entity.create", core::json::object({
          {"kind", "sprite"}, {"texture", id->to_string()},
        }));
        const std::string guid(created.root()["guid"].as_string());
        const auto entity = editor.scene().find_guid(*core::uuid::parse(guid));
        auto &picture = CONJURE_REQUIRE_NOT_NULL(context.world->get<renderer::sprite_component>(entity));
        auto &data = CONJURE_REQUIRE_NOT_NULL(context.world->get<renderer::sprite_animation_component>(entity));
        picture.size = math::vec2(4.0f);
        data.frame = core::string_id::intern("Blank");
        data.clip = core::string_id::intern("Blink");
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
        editor.pump(2);
        // The left edge crosses the box. It is clear in the manual picture and opaque in Blink.
        auto args = corners(0.25f, 0.42f, 0.4f, 0.58f);
        args.set("aspect", 1.0f);
        args.set("style", "intersect");
        args.set("precise", true);
        auto &clocks = CONJURE_REQUIRE_NOT_NULL(context.spritePlaybacks).entries;
        const auto found = clocks.find(entity.to_u64());
        REQUIRE(found != clocks.end());
        CHECK(picked(editor.ok("selection.box", args)) == sorted({guid}));
        found->second.stop(CONJURE_REQUIRE_NOT_NULL(context.world->get<renderer::sprite_animation_component>(entity)));
        editor.pump(1);
        CHECK(picked(editor.ok("selection.box", args)).empty());
        clocks.erase(entity.to_u64());
        CHECK(picked(editor.ok("selection.box", args)) == sorted({guid}));
        editor.pump(1);
        REQUIRE(clocks.find(entity.to_u64()) != clocks.end());
        (void) editor.ok("component.set_enabled", core::json::object({
          {"entity", guid}, {"type", "sprite_animation"}, {"enabled", false},
        }));
        CHECK(picked(editor.ok("selection.box", args)).empty());
    }

    TEST_CASE("selection.box - a cutout material finds the imported texture named only by its id") {
        editor_test::headless_editor editor = {};
        const auto card = testing::import_box_card(editor);

        // At the default 2D height of ten metres the four-metre card occupies 0.3 to 0.7.
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
        editor.pump(2);
        const auto over = [&](f32 left, f32 right) {
            auto args = corners(left, 0.42f, right, 0.58f);
            args.set("aspect", 1.0f);
            args.set("style", "intersect");
            args.set("precise", true);
            return picked(editor.ok("selection.box", args));
        };
        CHECK(over(0.25f, 0.4f).empty());
        CHECK(over(0.6f, 0.75f) == sorted({card.guid}));
    }

    TEST_CASE("selection.box - precise takes each visible mark once and clips depth only in perspective") {
        editor_test::headless_editor editor = {};
        const auto camera = editor.create_entity("Camera");
        (void) editor.ok("entity.set_transform", core::json::object({
          {"entity", camera}, {"position", core::json::array({0, 0, 20})},
        }));
        (void) editor.ok("component.add", core::json::object({{"entity", camera}, {"type", "camera"}}));
        (void) editor.ok("entity.set_enabled", core::json::object({{"entity", camera}, {"enabled", false}}));
        const auto both = add_sprite(editor, "Marked", math::vec3(0.0f), math::vec2(1.0f));
        (void) editor.ok("component.add", core::json::object({{"entity", both}, {"type", "camera"}}));
        const auto behind = add_sprite(editor, "Covered", math::vec3(0, 0, -1), math::vec2(1.0f));
        const auto off = add_sprite(editor, "Off", math::vec3(0.0f), math::vec2(1.0f));
        (void) editor.ok("component.set_enabled", core::json::object({
          {"entity", off}, {"type", "sprite"}, {"enabled", false},
        }));
        (void) editor.create_entity("Empty");
        auto args = corners(0.3f, 0.3f, 0.7f, 0.7f);
        args.set("style", "intersect");
        args.set("precise", true);
        for (const std::string_view mode : {"2d", "3d"}) {
            (void) editor.ok("view.set_mode", core::json::object({{"mode", mode}}));
            (void) editor.ok("view.set_camera", core::json::object({
              {"position", core::json::array({0, 0, 10})}, {"target", core::json::array({0, 0, 0})},
            }));
            editor.pump(2);
            editor.context().debug_draw().icons = true;
            const auto expected = mode == "2d" ? sorted({camera, both, behind}) : sorted({both, behind});
            CHECK(picked(editor.ok("selection.box", args)) == expected);
            editor.context().debug_draw().icons = false;
            CHECK(picked(editor.ok("selection.box", args)) == sorted({both, behind}));
        }
        (void) editor.ok("entity.set_enabled", core::json::object({{"entity", behind}, {"enabled", false}}));
        CHECK(picked(editor.ok("selection.box", args)) == sorted({both}));
    }

    TEST_CASE("selection.box - a camera mark in front of the eye still has to pass Near in 3D") {
        editor_test::headless_editor editor = {};
        const std::string camera = editor.create_entity("Camera");
        (void) editor.ok("entity.set_transform", core::json::object({
          {"entity", camera}, {"position", core::json::array({0, 0, 9})},
        }));
        (void) editor.ok("component.add", core::json::object({{"entity", camera}, {"type", "camera"}}));
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "3d"}}));
        (void) editor.ok("view.set_camera", core::json::object({
          {"position", core::json::array({0, 0, 10})}, {"target", core::json::array({0, 0, 0})},
          {"near", 2.0f}, {"far", 100.0f}, {"orthographic", false},
        }));
        editor.pump(2);
        editor.context().debug_draw().icons = true;
        auto args = corners(0.3f, 0.3f, 0.7f, 0.7f);
        args.set("style", "intersect");
        args.set("precise", true);
        CHECK(picked(editor.ok("selection.box", args)).empty());
        (void) editor.ok("view.set_camera", core::json::object({{"near", 0.5f}}));
        CHECK(picked(editor.ok("selection.box", args)) == std::vector{camera});
    }

    TEST_CASE("selection.box - precise Intersect follows fitted and fixed Far for pictures and particle marks") {
        editor_test::headless_editor editor = {};
        const auto far = add_sprite(editor, "Far", math::vec3(0, 0, -4000), math::vec2(20.0f));
        const auto across = add_sprite(editor, "Across", math::vec3(0, 0, -50), math::vec2(20.0f));
        const auto spray = editor.create_entity("Spray");
        (void) editor.ok("component.add", core::json::object({{"entity", spray}, {"type", "particle_emitter"}}));
        (void) editor.ok("entity.set_transform", core::json::object({
          {"entity", spray}, {"position", core::json::array({0, 0, -70})},
        }));
        (void) editor.ok("view.set_camera", core::json::object({
          {"position", core::json::array({0, 0, 10})}, {"target", core::json::array({0, 0, 0})},
        }));
        editor.pump(2);
        editor.context().debug_draw().icons = true;
        auto args = corners(0.0f, 0.0f, 1.0f, 1.0f);
        args.set("style", "intersect");
        args.set("precise", true);
        CHECK(picked(editor.ok("selection.box", args)) == sorted({far, across, spray}));
        (void) editor.ok("view.set_camera", core::json::object({{"far", 50}}));
        CHECK(picked(editor.ok("selection.box", args)) == sorted({across}));
    }

    TEST_CASE("selection.box - a headless projection reaches the same distant sprite as a centre pick") {
        editor_test::headless_editor editor = {};
        const auto far = add_sprite(editor, "Far", math::vec3(0.0f, 0.0f, -4000.0f), math::vec2(20.0f));
        (void) editor.ok("view.set_camera", core::json::object({
          {"position", core::json::array({0, 0, 10})}, {"target", core::json::array({0, 0, 0})},
        }));
        editor.pump(2);
        const auto args = core::json::object({
          {"from", core::json::array({0.4, 0.4})}, {"to", core::json::array({0.6, 0.6})},
        });
        CHECK(picked(editor.ok("selection.box", args)) == sorted({far}));
        CHECK(editor.ok("view.pick").root()["hit"].as_bool());
        (void) editor.ok("view.set_camera", core::json::object({{"far", 1500}}));
        CHECK(picked(editor.ok("selection.box", args)).empty());
    }

    TEST_CASE("selection.box - a fixed Far in perspective takes what is drawn whole and nothing out of range") {
        editor_test::headless_editor editor = {};
        // The eye at (0, 0, 10) and Far 50. "Aside" is 40 deep and 53 away, "Within" 40 deep and 47 away. The floor's
        // middle is 70 away and its corners lie 42 from that, so it is drawn whole. The wall's is 100 away.
        const std::string aside = add_sprite(editor, "Aside", math::vec3(35.0f, 0.0f, -30.0f), math::vec2(1.0f));
        const std::string within = add_sprite(editor, "Within", math::vec3(25.0f, 0.0f, -30.0f), math::vec2(1.0f));
        const std::string floor = add_sprite(editor, "Floor", math::vec3(0.0f, 0.0f, -60.0f), math::vec2(60.0f));
        const std::string wall = add_sprite(editor, "Wall", math::vec3(0.0f, 0.0f, -90.0f), math::vec2(60.0f));
        const auto add_light = [&editor](std::string_view name, const math::vec3 &position) {
            const std::string guid = editor.create_entity(name);
            (void) editor.ok("entity.set_transform", core::json::object({
              {"entity", guid},
              {"position", core::json::array({position.x, position.y, position.z})},
            }));
            (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", "light"}}));
            return guid;
        };
        // A light is a mark at a point: half its box is within Far here, and its position is not.
        const std::string lampBeyond = add_light("Lamp beyond", math::vec3(0.0f, 0.0f, -40.1f));
        const std::string lampWithin = add_light("Lamp within", math::vec3(0.0f, 0.0f, -39.0f));
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "3d"}}));
        (void) editor.ok("view.set_camera", core::json::object({
          {"position", core::json::array({0.0f, 0.0f, 10.0f})},
          {"target", core::json::array({0.0f, 0.0f, 0.0f})},
          {"far", 50.0f},
        }));
        editor.pump(2);
        const auto taken = [&editor](std::string_view style) {
            core::json::document args = corners(0.0f, 0.0f, 1.0f, 1.0f);
            args.set("style", style);
            args.set("aspect", 2.0f);
            return picked(editor.ok("selection.box", std::move(args)));
        };
        for (const std::string_view style : {"encompass", "origin", "intersect"}) {
            CAPTURE(style);
            CHECK(taken(style) == sorted({within, floor, lampWithin}));
        }
        // With a Far beyond them all the view shows every one, so the box had them in it.
        (void) editor.ok("view.set_camera", core::json::object({{"far", 200.0f}}));
        CHECK(taken("encompass") == sorted({aside, within, floor, wall, lampBeyond, lampWithin}));

        // An orthographic view cuts straight ahead: 40 deep is in front of Far, 70 behind it. Marks have no depth
        // there.
        (void) editor.ok("view.set_camera", core::json::object({
          {"orthographic", true}, {"orthographicHeight", 80.0f}, {"far", 50.0f},
        }));
        CHECK(taken("encompass") == sorted({aside, within, lampBeyond, lampWithin}));
    }

    TEST_CASE("selection.box - selects as the user's style says, or by the style given, in 2D and 3D") {
        editor_test::headless_editor editor = {};
        const std::string crate = add_sprite(editor, "Crate", math::vec3(0.0f), math::vec2(1.0f));
        const std::string hidden = add_sprite(editor, "Hidden", math::vec3(0.0f, 0.0f, -2.0f), math::vec2(0.5f));
        const std::string edge = add_sprite(editor, "Edge", math::vec3(2.0f, 0.0f, 0.0f), math::vec2(1.0f));
        const std::string back = add_sprite(editor, "Back", math::vec3(0.0f, 0.0f, -4.0f), math::vec2(60.0f));
        for (const std::string_view mode : {"2d", "3d"}) {
            CAPTURE(mode);
            (void) editor.ok("view.set_mode", core::json::object({{"mode", mode}}));
            // The height the view shows at z = 0 is 10 in both, and the box is 4 wide: its right side cuts "Edge".
            (void) editor.ok("view.set_camera", core::json::object({
              {"position", core::json::array({0.0f, 0.0f, 10.0f})},
              {"target", core::json::array({0.0f, 0.0f, 0.0f})},
            }));
            editor.pump(2);
            const math::mat4 clip = editor.context().camera().projection_matrix(1.0f) *
              editor.context().camera().view_matrix();
            const auto seen = [&clip](f32 x, f32 y) {
                const math::vec4 point = clip * math::vec4(x, y, 0.0f, 1.0f);
                return math::vec2(point.x / point.w * 0.5f + 0.5f, 0.5f - point.y / point.w * 0.5f);
            };
            const math::vec2 from = seen(-2.0f, 2.0f);
            const math::vec2 to = seen(2.0f, -2.0f);
            core::json::document args = corners(from.x, from.y, to.x, to.y);
            args.set("aspect", 1.0f);
            const core::json::document whole = editor.ok("selection.box", args);
            CHECK(whole.root()["style"].as_string() == "encompass");
            CHECK(picked(whole) == sorted({crate, hidden}));        // hidden behind the crate, and taken
            CHECK(whole.root()["count"].as_u64() == 2);
            CHECK(editor.context().selection().size() == 2);

            args.set("style", "intersect");
            CHECK(picked(editor.ok("selection.box", args)) == sorted({crate, hidden, edge}));
            args.set("style", "origin");
            CHECK(picked(editor.ok("selection.box", args)) == sorted({crate, hidden, edge, back}));
        }
        // The user's choice counts where no style is given.
        (void) editor.ok("editor.preferences.set", core::json::object({{"boxSelection", "origin"}}));
        const core::json::document chosen = editor.ok("selection.box", corners(0.0f, 0.0f, 1.0f, 1.0f));
        CHECK(chosen.root()["style"].as_string() == "origin");
    }

    TEST_CASE("selection.box - in 2D the game's camera is taken as a click picks it, as far out as the editor's") {
        editor_test::headless_editor editor = {};
        const std::string camera = editor.create_entity("Camera");
        (void) editor.ok("entity.set_transform", core::json::object({
          {"entity", camera},
          {"position", core::json::array({0.0f, 0.0f, 10.0f})},
        }));
        (void) editor.ok("component.add", core::json::object({{"entity", camera}, {"type", "camera"}}));
        (void) editor.ok("view.set_mode", core::json::object({{"mode", "2d"}}));
        editor.pump(2);
        const core::json::document clicked = editor.ok("view.pick", core::json::object({{"x", 0.5f}, {"y", 0.5f}}));
        REQUIRE(clicked.root()["guid"].as_string() == camera);
        for (const std::string_view style : {"encompass", "origin", "intersect"}) {
            CAPTURE(style);
            core::json::document args = corners(0.1f, 0.1f, 0.9f, 0.9f);
            args.set("style", style);
            CHECK(picked(editor.ok("selection.box", std::move(args))) == std::vector{camera});
        }
    }

    TEST_CASE("selection.box - adds and switches, is no edit, and refuses corners outside the view") {
        editor_test::headless_editor editor = {};
        const std::string one = add_sprite(editor, "One", math::vec3(0.0f), math::vec2(1.0f));
        const std::string other = editor.create_entity("Other");
        (void) editor.ok("view.set_camera", core::json::object({
          {"position", core::json::array({0.0f, 0.0f, 10.0f})},
          {"target", core::json::array({0.0f, 0.0f, 0.0f})},
        }));
        editor.pump(2);
        const auto select = [&editor](std::string_view mode) {
            core::json::document args = corners(0.0f, 0.0f, 1.0f, 1.0f);
            args.set("mode", mode);
            return editor.ok("selection.box", std::move(args)).root()["count"].as_u64();
        };
        (void) editor.ok("selection.set", core::json::object({{"entities", core::json::array({other})}}));
        const usize history = editor.context().undo().size();
        CHECK(select("add") == 2);
        CHECK(select("toggle") == 1);
        CHECK(editor.context().selection().primary().to_string() == other);
        CHECK(select("toggle") == 2);
        CHECK(select("replace") == 1);
        CHECK(editor.context().selection().primary().to_string() == one);
        CHECK(editor.context().undo().size() == history);

        CHECK(editor.fail("selection.box", corners(0.0f, 0.0f, 1.5f, 1.0f)) == protocol_error_code::INVALID_ARGS);
        CHECK(editor.fail("selection.box", corners(-0.1f, 0.0f, 1.0f, 1.0f)) == protocol_error_code::INVALID_ARGS);
        core::json::document huge = core::json::object({
          {"from", core::json::array({1.0e39, 0.0})},
          {"to", core::json::array({1.0, 1.0})},
        });
        CHECK(editor.fail("selection.box", std::move(huge)) == protocol_error_code::INVALID_ARGS);
        core::json::document half = core::json::object({{"from", core::json::array({0.0f, 0.0f})}});
        CHECK(editor.fail("selection.box", std::move(half)) == protocol_error_code::INVALID_ARGS);
        core::json::document flat = corners(0.0f, 0.0f, 1.0f, 1.0f);
        flat.set("aspect", 0.0f);
        CHECK(editor.fail("selection.box", std::move(flat)) == protocol_error_code::INVALID_ARGS);
        CHECK(editor.context().selection().size() == 1);
    }
#endif
}
