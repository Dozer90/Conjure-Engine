#include "conjure/testing/doctest.h"

#include "conjure/testing/allocation_scope.h"
#include "editor_test_support.h"

#include "kit/support/kit_test_support.h"
#include "ui/draw_test_support.h"
#include "ui/panel_test_support.h"

#include "editor/ui/panels/priority_list.h"
#include "editor/ui/panels/priority_order.h"

#include "conjure/core/json/document.h"
#include "conjure/editor/kit/kit.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/selection_set.h"
#include "conjure/editor/ui/editor_workspace.h"
#include "conjure/editor/ui/imgui_frame_scope.h"
#include "conjure/editor/ui/panels/inspector_panel.h"
#include "conjure/editor/undo_stack.h"
#include "conjure/scene/scene_manager.h"

#include <algorithm>
#include <array>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::ui;
using namespace conjure::editor::ui::priorities;

namespace priority_test {

    struct game {
        editor_test::headless_editor editor = {};
        order_list order = {};

        std::string add(std::string_view name, const core::json::document &components) {
            const auto reply = editor.ok("entity.create", core::json::object({
              {"name", name}, {"components", components},
            }));
            return std::string(reply.root()["guid"].as_string());
        }

        template <typename Value>
        void set(std::string_view object, std::string_view path, const Value &value) {
            (void) editor.ok("component.set", core::json::object({
              {"entity", object}, {"path", path}, {"value", value},
            }));
        }

        void disable(std::string_view object, std::string_view type) {
            (void) editor.ok("component.set_enabled", core::json::object({
              {"entity", object}, {"type", type}, {"enabled", false},
            }));
        }

        std::string camera() {
            return add("Lookout", core::json::object({
              {"camera", core::json::object({{"priority", 90}})},
              {"post_process", core::json::object({
                {"priority", 10}, {"overridePostProcess", true}, {"postProcess", core::json::object({
                  {"bloomIntensity", 0.1f},
                })},
              })},
            }));
        }

        std::string volume(i32 priority) {
            return add("Tunnel", core::json::object({
              {"post_process_volume", core::json::object({
                {"priority", priority}, {"overrideBloomIntensity", true}, {"bloomIntensity", 0.6f},
                {"fadeDistance", 2.0f}, {"size", core::json::array({2, 2, 2})},
              })},
            }));
        }

        std::span<const entry> show(group selected, usize settingIndex = 0) {
            editor.pump(2);
            (void) order.refresh(editor.context(), selected, settingIndex);
            return order.rows();
        }
    };

    struct view : game {
        property_drawer_registry drawers = {};
        priority_list panel{drawers};
        imgui_frame_scope scope{editor_ui_test::display_size()};
        editor_test::ui_kit ui = {};

        view() {
            panel.set_open(true);
        }

        void draw(u32 press = 0) {
            editor_ui_test::draw_kit_panel(editor, panel, scope, press);
        }

        void settle() {
            draw();
            draw();
            draw();
        }

        kit::record_item item(kit::widget_kind type, usize index = 0) {
            for (const auto &part : ui.kit().record().items()) {
                if (part.kind == type && index-- == 0) {
                    return part;
                }
            }
            FAIL("The expected control is missing");
            return {};
        }

        void enter(usize index, const char *expression) {
            editor_ui_test::activate_text_field(item(kit::widget_kind::NUMBER_FIELD, index).id);
            draw();
            draw();
            kit_test::type_text(expression);
            draw();
            kit_test::key(ImGuiKey_Enter, true);
            draw();
            kit_test::key(ImGuiKey_Enter, false);
            settle();
        }

        void choose(usize index, std::string_view label) {
            press(kit::widget_kind::DROPDOWN, index);
            const auto &record = ui.kit().record();
            u32 id = 0;
            for (const auto &part : record.items()) {
                if (part.kind == kit::widget_kind::LIST_ROW && record.text_of(part) == label) {
                    id = part.id;
                }
            }
            CAPTURE(label);
            REQUIRE(id != 0);
            draw(id);
            settle();
        }

        void click(usize index) {
            const auto bounds = item(kit::widget_kind::TABLE_ROW, index).bounds;
            const math::vec2 point(bounds.min.x + 32.0f, bounds.centre().y);
            scope.set_mouse(point, false);
            draw();
            scope.set_mouse(point, true);
            draw();
            scope.set_mouse(point, false);
            draw();
        }

        void press(kit::widget_kind type, usize index) {
            draw(item(type, index).id);
            settle();
        }

        core::json::document get(std::string_view object, std::string_view path) {
            const auto got = editor.ok("component.get", core::json::object({{"entity", object}, {"path", path}}));
            return core::json::document::from_value(got.root()["value"]);
        }
    };
}

TEST_SUITE("editor/ui/panels/priority_list") {
    TEST_CASE("priority_list - a camera wins a volume tie and only active overrides at the eye count") {
        priority_test::game game = {};
        const auto camera = game.camera();
        const auto cave = game.volume(10);
        const auto high = game.volume(50);
        game.disable(high, "post_process_volume");
        const auto outside = game.volume(40);
        game.set(outside, "transform.position.x", 8);
        auto rows = game.show(group::POST, 1);
        REQUIRE(rows.size() == 4);
        CHECK(rows[0].result == "Switched off");
        CHECK(rows[1].result == "Outside the volume");
        CHECK(rows[2].guid.to_string() == camera);
        CHECK(rows[2].result == "Winner · Camera wins ties");
        CHECK(rows[3].result == "Tied with Lookout");

        game.set(cave, "post_process_volume.priority", 12);
        game.set(cave, "post_process_volume.bloomIntensity", 0.1f);
        rows = game.show(group::POST, 1);
        CHECK(rows[2].guid.to_string() == cave);
        CHECK(rows[2].winner);
        game.set(cave, "post_process_volume.overrideBloomIntensity", false);
        rows = game.show(group::POST, 1);
        CHECK(rows[2].result == "Override not ticked");
        CHECK(rows[3].winner);
        game.set(camera, "camera.postProcess", false);
        for (const auto &row : game.show(group::POST, 1)) {
            CHECK(row.excluded);
            CHECK_FALSE(row.winner);
        }
    }

    TEST_CASE("priority_list - moving the game camera reveals both fade weights and the final bloom") {
        priority_test::game game = {};
        const auto tunnel = game.volume(20);
        const auto initial = game.show(group::POST, 1);
        REQUIRE(initial.size() == 1);
        CHECK(initial.front().result == "No game camera");
        const auto camera = game.camera();
        game.set(camera, "transform.position.x", 2);
        const auto rows = game.show(group::POST, 1);
        REQUIRE(rows.size() == 2);
        CHECK(rows[0].weight == 0.5f);
        CHECK(rows[1].weight == 0.5f);
        CHECK(game.order.blend() == "Blend · 50% over 50% · Result 0.35");
        game.set(tunnel, "post_process_volume.overrideBloomEnabled", true);
        game.set(camera, "transform.position.x", 2.5f);
        CHECK(game.show(group::POST, 2).front().result == "Outside or below half fade");
        game.set(camera, "transform.position.x", 4);
        CHECK(game.show(group::POST, 1).front().excluded);
        CHECK(game.order.blend().empty());
    }

    TEST_CASE("priority_list - Is Main outranks Priority and a disabled camera cannot win") {
        priority_test::game game = {};
        const auto low = game.camera();
        const auto high = game.add("Higher", core::json::object({
          {"camera", core::json::object({{"isMain", false}, {"priority", 500}})},
        }));
        auto rows = game.show(group::CAMERAS);
        REQUIRE(rows.size() == 2);
        CHECK(rows[0].guid.to_string() == low);
        CHECK(rows[0].winner);
        CHECK(rows[1].result == "Is Main not ticked");
        game.disable(low, "camera");
        rows = game.show(group::CAMERAS);
        CHECK(rows[0].excluded);
        CHECK(rows[1].guid.to_string() == high);
        CHECK(rows[1].winner);
    }

    TEST_CASE("priority_list - scene settings resolve each tick separately with the lower saved ID first") {
        priority_test::game game = {};
        const auto both = core::json::object({
          {"render_settings", core::json::object({{"priority", 4}, {"overridePostProcess", true}})},
        });
        const auto a = game.add("A", both);
        const auto b = game.add("B", both);
        const auto third = game.add("C", core::json::object({
          {"render_settings", core::json::object({
            {"priority", 9}, {"overridePostProcess", false}, {"overrideSsao", true},
          })},
        }));
        const auto rows = game.show(group::SCENE, 1);
        REQUIRE(rows.size() == 3);
        CHECK(rows[0].excluded);
        CHECK(rows[1].guid.to_string() == std::min(a, b));
        CHECK(rows[1].winner);
        CHECK_FALSE(rows[2].winner);
        const auto ao = game.show(group::SCENE, 13);
        CHECK(ao[0].guid.to_string() == third);
        CHECK(ao[0].winner);
    }

    TEST_CASE("priority_list - screen sprites lead world strips and quads in reverse paint order") {
        priority_test::game game = {};
        const auto world = game.add("World", core::json::object({{"sprite", core::json::document::object()}}));
        game.set(world, "sprite.space", "WORLD");
        const auto screen = game.add("UI", core::json::object({{"sprite", core::json::object({
          {"space", "SCREEN"}, {"order", -5},
        })}}));
        (void) game.add("Line", core::json::object({{"conjure.renderer.line", core::json::document::object()}}));
        (void) game.add("Trail", core::json::object({{"conjure.renderer.trail", core::json::document::object()}}));
        auto rows = game.show(group::DRAWING);
        REQUIRE(rows.size() == 4);
        CHECK(rows[0].guid.to_string() == screen);
        CHECK(rows[0].winner);
        CHECK(rows[1].type == kind::TRAIL);
        CHECK(rows[2].type == kind::LINE);
        CHECK(rows[3].guid.to_string() == world);
        game.set(world, "sprite.layer", 1);
        rows = game.show(group::DRAWING);
        CHECK(rows[1].guid.to_string() == world);
    }

    TEST_CASE("priority_list - Window opens the list and a Priority row offers the same destination") {
        priority_test::view view = {};
        editor_workspace workspace = {};
        workspace.create_default_panels(view.editor.context());
        REQUIRE(workspace.panels().find("priority_list") != nullptr);
        CHECK_FALSE(workspace.panels().find("priority_list")->openByDefault);
        REQUIRE(workspace.show_panel("priority_list"));
        CHECK(workspace.find_panel("priority_list")->is_open());
        const auto id = view.volume(4);
        view.editor.context().selection().set(std::array{core::uuid::parse(id).value()});
        inspector_panel inspector(view.drawers);
        const auto draw = [&] { editor_ui_test::draw_kit_panel(view.editor, inspector, view.scope); };
        draw();
        draw();
        const auto &record = view.ui.kit().record();
        std::optional<math::vec2> point = {};
        for (const auto &item : record.items()) {
            if (item.kind == kit::widget_kind::PROPERTY_ROW && record.key_of(item) == "/priority") {
                point = item.bounds.min + math::vec2(60.0f, 11.0f);
            }
        }
        REQUIRE(point.has_value());
        editor_ui_test::right_click_row(*point, draw);
        CHECK(std::ranges::any_of(record.items(), [&](const auto &item) {
            return item.kind == kit::widget_kind::MENU_ITEM && record.key_of(item) == "show_priority";
        }));
    }

    TEST_CASE("priority_list - a click selects and Enter reveals the volume value, a double click its priority") {
        priority_test::view view = {};
        const auto eye = view.camera();
        const auto cave = view.volume(7);
        view.editor.pump(2);
        view.settle();
        view.click(1);
        CHECK(view.editor.context().selection().primary().to_string() == cave);
        CHECK_FALSE(view.panel.take_target().has_value());
        view.scope.set_mouse(math::vec2(1100.0f, 750.0f), false);
        view.draw();
        kit_test::key(ImGuiKey_Enter, true);
        view.draw();
        kit_test::key(ImGuiKey_Enter, false);
        view.draw();
        const auto chosen = view.panel.take_target();
        REQUIRE(chosen.has_value());
        CHECK(chosen->entity.to_string() == cave);
        CHECK(chosen->pointer == "/bloomIntensity");
        view.panel.show(component(kind::OVERRIDE), *core::uuid::parse(eye));
        view.settle();
        const auto row = view.item(kit::widget_kind::TABLE_ROW).bounds;
        editor_ui_test::double_click({row.min.x + 32.0f, row.centre().y}, [&] { view.draw(); });
        const auto opened = view.panel.take_target();
        REQUIRE(opened.has_value());
        CHECK(opened->entity.to_string() == eye);
        CHECK(opened->path == "conjure.renderer.post_process.priority");
        CHECK(view.editor.context().selection().primary().to_string() == eye);
    }

    TEST_CASE("priority_list - a disabled volume accepts maths and follows the edit with one Undo step") {
        priority_test::view view = {};
        (void) view.camera();
        const auto cave = view.volume(4);
        view.disable(cave, "post_process_volume");
        view.editor.pump(2);
        view.settle();
        const auto first = view.item(kit::widget_kind::NUMBER_FIELD, 2).id;
        const auto depth = view.editor.context().undo().cursor();
        view.enter(2, "8*3");
        CHECK(view.get(cave, "post_process_volume.priority").root().as_i64() == 24);
        CHECK(view.editor.context().undo().cursor() == depth + 1);
        CHECK(view.editor.context().selection().primary().to_string() == cave);
        CHECK(view.item(kit::widget_kind::NUMBER_FIELD).id == first);
        CHECK_FALSE(view.panel.take_target().has_value());
        (void) view.editor.ok("history.undo");
        view.settle();
        CHECK(view.get(cave, "post_process_volume.priority").root().as_i64() == 4);
        CHECK(view.item(kit::widget_kind::NUMBER_FIELD, 2).id == first);
        (void) view.editor.ok("history.redo");
        view.settle();
        CHECK(view.get(cave, "post_process_volume.priority").root().as_i64() == 24);
        CHECK(view.item(kit::widget_kind::NUMBER_FIELD).id == first);
    }

    TEST_CASE("priority_list - Is Main, scene priority and both 2D fields write only their own component") {
        priority_test::view view = {};
        const auto object = view.add("Many", core::json::object({
          {"camera", core::json::document::object()}, {"render_settings", core::json::document::object()},
          {"sprite", core::json::document::object()},
        }));
        const auto id = *core::uuid::parse(object);
        view.editor.pump(2);
        view.panel.show(component(kind::CAMERA), id);
        view.settle();
        view.press(kit::widget_kind::CHECKBOX, 0);
        CHECK_FALSE(view.get(object, "camera.isMain").root().as_bool(true));
        view.panel.show(component(kind::SETTINGS), id);
        view.settle();
        view.enter(0, "64");
        CHECK(view.get(object, "render_settings.priority").root().as_i64() == 64);
        CHECK(view.get(object, "camera.priority").root().as_i64() == 0);
        view.panel.show(component(kind::SPRITE), id);
        view.settle();
        view.enter(0, "-7");
        view.enter(1, "35");
        CHECK(view.get(object, "sprite.layer").root().as_i64() == -7);
        CHECK(view.get(object, "sprite.order").root().as_i64() == 35);
        (void) view.editor.ok("history.undo");
        CHECK(view.get(object, "sprite.layer").root().as_i64() == -7);
        CHECK(view.get(object, "sprite.order").root().as_i64() == 0);
    }

    TEST_CASE("priority_list - a pinned volume value keeps its tick at Stop but its unpinned priority returns") {
        priority_test::view view = {};
        const auto cave = view.volume(4);
        view.set(cave, "post_process_volume.overrideBloomIntensity", false);
        (void) view.editor.ok("play.start");
        view.settle();
        view.press(kit::widget_kind::CHECKBOX, 0);
        view.enter(1, "0.75");
        view.press(kit::widget_kind::PIN_TOGGLE, 1);
        REQUIRE(view.editor.context().play().persisted().entries().size() == 2);
        view.enter(0, "20");
        CHECK(view.get(cave, "post_process_volume.priority").root().as_i64() == 20);
        (void) view.editor.ok("play.stop");
        view.settle();
        CHECK(view.get(cave, "post_process_volume.overrideBloomIntensity").root().as_bool());
        CHECK(view.get(cave, "post_process_volume.bloomIntensity").root().as_f32() == 0.75f);
        CHECK(view.get(cave, "post_process_volume.priority").root().as_i64() == 4);
        (void) view.editor.ok("history.undo");
        CHECK_FALSE(view.get(cave, "post_process_volume.overrideBloomIntensity").root().as_bool());
    }

    TEST_CASE("priority_list - the selected setting edits the right value and respects its Inspector limits") {
        priority_test::view view = {};
        const auto cave = view.volume(7);
        view.set(cave, "post_process_volume.overrideBloomEnabled", true);
        view.set(cave, "post_process_volume.bloomEnabled", true);
        const auto eye = view.camera();
        view.editor.pump(2);
        view.settle();
        view.enter(1, "10");
        CHECK(view.get(eye, "post_process.postProcess.bloomIntensity").root().as_f32() == 1.0f);
        CHECK(view.get(cave, "post_process_volume.bloomIntensity").root().as_f32() == 0.6f);
        view.choose(1, "Bloom enabled");
        view.choose(2, "Off");
        CHECK_FALSE(view.get(cave, "post_process_volume.bloomEnabled").root().as_bool(true));
        CHECK(view.get(cave, "post_process_volume.overrideBloomEnabled").root().as_bool());
        (void) view.editor.ok("history.undo");
        CHECK(view.get(cave, "post_process_volume.bloomEnabled").root().as_bool());
    }

    TEST_CASE("priority_list - dragging past another row sorts only on release and coalesces the movement") {
        priority_test::view view = {};
        (void) view.camera();
        const auto cave = view.volume(9);
        view.editor.pump(2);
        view.settle();
        const auto field = view.item(kit::widget_kind::NUMBER_FIELD, 2);
        const auto point = field.bounds.centre();
        const auto depth = view.editor.context().undo().cursor();
        view.scope.set_mouse(point, false);
        view.draw();
        view.scope.set_mouse(point, true);
        view.draw();
        for (const auto distance : {20.0f, 40.0f, 60.0f}) {
            view.scope.set_mouse(point + math::vec2(distance, 0.0f), true);
            view.draw();
            CHECK(view.item(kit::widget_kind::NUMBER_FIELD, 2).id == field.id);
        }
        REQUIRE(view.get(cave, "post_process_volume.priority").root().as_i64() > 10);
        view.scope.set_mouse(point + math::vec2(60.0f, 0.0f), false);
        view.settle();
        CHECK(view.item(kit::widget_kind::NUMBER_FIELD).id == field.id);
        CHECK(view.editor.context().selection().primary().to_string() == cave);
        CHECK(view.editor.context().undo().cursor() == depth + 1);
        (void) view.editor.ok("history.undo");
        CHECK(view.get(cave, "post_process_volume.priority").root().as_i64() == 9);
    }

    TEST_CASE("priority_list - a drag outside the list cannot leave the next edit unsorted") {
        priority_test::view view = {};
        (void) view.camera();
        const auto cave = view.volume(9);
        view.editor.pump(2);
        view.settle();
        const auto field = view.item(kit::widget_kind::NUMBER_FIELD, 2);
        const auto point = field.bounds.centre();
        const math::vec2 outside(editor_ui_test::PANEL_SIZE.x + 20.0f, point.y);
        view.scope.set_mouse(point, false);
        view.draw();
        view.scope.set_mouse(point, true);
        view.draw();
        view.scope.set_mouse(outside, true);
        view.draw();
        REQUIRE(view.get(cave, "post_process_volume.priority").root().as_i64() > 10);
        view.draw();
        CHECK(view.item(kit::widget_kind::NUMBER_FIELD, 2).id == field.id);

        SUBCASE("release outside") {
            view.scope.set_mouse(outside, false);
            view.settle();
            CHECK(view.item(kit::widget_kind::NUMBER_FIELD).id == field.id);
        }
        SUBCASE("Escape while held") {
            kit_test::key(ImGuiKey_Escape, true);
            view.draw();
            kit_test::key(ImGuiKey_Escape, false);
            view.scope.set_mouse(outside, false);
            view.draw();
            CHECK(view.item(kit::widget_kind::NUMBER_FIELD, 2).id == field.id);
        }
        SUBCASE("close while held and release while hidden") {
            view.panel.set_open(false);
            view.scope.set_mouse(outside, false);
            view.draw();
            view.panel.set_open(true);
            view.draw();
            CHECK(view.item(kit::widget_kind::NUMBER_FIELD).id == field.id);
        }

        view.set(cave, "post_process_volume.priority", 1);
        view.draw();
        CHECK(view.item(kit::widget_kind::NUMBER_FIELD, 2).id == field.id);
        view.set(cave, "post_process_volume.priority", 12);
        view.draw();
        CHECK(view.item(kit::widget_kind::NUMBER_FIELD).id == field.id);
    }

    TEST_CASE("priority_list - the winner stays green when its row is selected") {
        priority_test::view view = {};
        const auto eye = view.camera();
        (void) view.volume(7);
        view.editor.pump(2);
        view.editor.context().selection().clear();
        view.settle();
        const auto check = [&] {
            const auto &record = view.ui.kit().record();
            const auto found = std::ranges::find_if(record.items(), [&](const auto &item) {
                return item.kind == kit::widget_kind::LABEL && record.text_of(item) == "Winner";
            });
            REQUIRE(found != record.items().end());
            CHECK(found->text == kit::colour_token::ONLINE);
        };
        check();
        view.click(0);
        view.settle();
        REQUIRE(view.editor.context().selection().primary().to_string() == eye);
        check();
    }

    TEST_CASE("priority_list - an unused group explains the empty space until a row arrives") {
        priority_test::view view = {};
        view.settle();
        view.choose(0, "Cameras");
        const auto &record = view.ui.kit().record();
        const auto &note = CONJURE_REQUIRE_NOT_NULL(record.find("unused"));
        CHECK(record.text_of(note) == "Nothing in this scene uses it.");
        CHECK(note.text == kit::colour_token::MUTED);
        CHECK(record.find("order") == nullptr);
        (void) view.camera();
        view.editor.pump(2);
        view.settle();
        CHECK(record.find("unused") == nullptr);
        CHECK(view.item(kit::widget_kind::TABLE_ROW).bounds.height() > 0.0f);
    }

    TEST_CASE("priority_list - the linked game camera follows removal down to an empty list") {
        priority_test::view view = {};
        REQUIRE(view.show(group::POST).empty());
        const auto eye = view.camera();
        view.editor.pump(2);
        view.settle();
        view.editor.context().selection().clear();
        const auto link = CONJURE_REQUIRE_NOT_NULL(view.ui.kit().record().find("camera"));
        view.draw(link.id);
        view.settle();
        CHECK(view.editor.context().selection().primary().to_string() == eye);
        (void) view.editor.ok("entity.destroy", core::json::object({{"entity", eye}}));
        view.settle();
        CHECK(view.ui.kit().record().find("camera") == nullptr);
        CHECK(view.show(group::POST).empty());
        CHECK(std::ranges::none_of(view.ui.kit().record().items(), [](const auto &part) {
            return part.kind == kit::widget_kind::TABLE_ROW;
        }));
    }

    TEST_CASE("priority_list - a second loaded level takes edits without changing its neighbour") {
        priority_test::view view = {};
        const auto away = view.volume(6);
        const std::string path = "assets://scenes/other.scene.json";
        (void) view.editor.ok("scene.save_as", core::json::object({{"path", path}}));
        (void) view.editor.ok("scene.new", core::json::object({{"name", "Home"}, {"discard", true}}));
        const auto home = view.volume(3);
        (void) view.editor.ok("play.start");
        auto &context = view.editor.context();
        CONJURE_REQUIRE_OK(context.scene_manager().load_file(context.filesystem(), path, scene::load_mode::ADDITIVE));
        view.settle();
        view.enter(0, "12");
        CHECK(view.get(away, "post_process_volume.priority").root().as_i64() == 12);
        CHECK(view.get(home, "post_process_volume.priority").root().as_i64() == 3);
        (void) view.editor.ok("play.stop");
        view.settle();
        const auto rows = view.show(group::POST);
        REQUIRE(rows.size() == 1);
        CHECK(rows.front().guid.to_string() == home);
        CHECK(rows.front().priority == 3);
    }

    TEST_CASE("priority_list - 1000 cameras idle without allocation and report one edit and redraw") {
        priority_test::view view = {};
        const auto batch = view.editor.ok("entity.create_many", core::json::object({
          {"count", 1000}, {"nameFormat", "View {i}"},
          {"components", core::json::object({{"camera", core::json::document::object()}})},
        }));
        REQUIRE(batch.root()["guids"].size() == 1000);
        const auto last = batch.root()["guids"][999].as_string();
        view.editor.pump(2);
        view.panel.show(component(kind::CAMERA), *core::uuid::parse(last));
        view.settle();
        view.settle();
        CONJURE_CHECK_NO_ALLOCATIONS(view.draw());
        CONJURE_CHECK_NO_ALLOCATIONS(view.draw());
        const auto before = view.editor.context().undo().cursor();
        const testing::allocation_scope allocations = {};
        view.set(last, "camera.priority", 12);
        view.draw();
        const auto count = allocations.allocation_count();
        const auto bytes = allocations.allocated_bytes();
        MESSAGE("component.set and first list frame for 1000 cameras took ", count,
          " allocations, ", bytes, " bytes");
        CHECK(view.editor.context().undo().cursor() == before + 1);
        REQUIRE(view.show(group::CAMERAS).size() == 1000);
        CHECK(view.order.rows().front().guid.to_string() == last);
        view.settle();
        CONJURE_CHECK_NO_ALLOCATIONS(view.draw());
    }
}

#endif
