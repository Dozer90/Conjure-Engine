#include "conjure/testing/doctest.h"

#include "editor_test_support.h"

#include "editor/core/component_access.h"
#include "editor/ui/panels/entity_menu.h"
#include "editor/ui/panels/inspector_selection.h"
#include "kit/support/kit_test_support.h"
#include "ui/draw_test_support.h"
#include "ui/panel_test_support.h"

#include "conjure/core/json/document.h"
#include "conjure/core/json/json.h"
#include "conjure/core/math.h"
#include "conjure/core/string_id.h"
#include "conjure/core/uuid.h"
#include "conjure/ecs/world.h"
#include "conjure/editor/editor_command.h"
#include "conjure/editor/kit/colour_picker.h"
#include "conjure/editor/kit/kit.h"
#include "conjure/editor/persist_list.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/selection_set.h"
#include "conjure/editor/ui/imgui_frame_scope.h"
#include "conjure/editor/ui/panels/inspector_panel.h"
#include "conjure/editor/ui/property_drawer.h"
#include "conjure/editor/undo_stack.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::ui;

namespace selection_test {
    constexpr std::string_view TRANSFORM = "conjure.scene.local_transform";
    constexpr std::string_view LIGHT = "conjure.renderer.light";
    constexpr std::string_view SPRITE = "conjure.renderer.sprite";
    using kind = kit::widget_kind;

    [[nodiscard]] core::uuid guid(const std::string &text) {
        return core::uuid::parse(text).value();
    }

    // Use the frame record for addresses. In particular, never manufacture the target scope we want to test.
    struct inspector {
        editor_test::headless_editor editor = {};
        std::string first = editor.create_entity("A");
        std::string last = editor.create_entity("B");
        property_drawer_registry drawers = {};
        inspector_panel panel{drawers};
        imgui_frame_scope scope{editor_ui_test::display_size()};
        editor_test::ui_kit ui = {};

        void select() {
            editor.context().selection().set(std::array{guid(first), guid(last)});
        }

        void draw(u32 activate = 0) {
            editor_ui_test::draw_kit_panel(editor, panel, scope, activate);
        }

        void refresh() {
            draw();
            draw();
        }

        [[nodiscard]] const kit::frame_record &record() {
            return ui.kit().record();
        }

        [[nodiscard]] std::string_view title() {
            const auto *name = record().find("##name");
            REQUIRE(name != nullptr);
            return record().text_of(*name);
        }

        [[nodiscard]] const kit::record_item *find(kind type, std::string_view key, std::string_view section = {}) {
            bool inside = section.empty();
            for (const auto &item : record().items()) {
                if (item.kind == kind::SECTION && !section.empty()) {
                    inside = record().key_of(item) == section;
                }
                if (inside && item.kind == type && record().key_of(item) == key) {
                    return &item;
                }
            }
            return nullptr;
        }

        [[nodiscard]] kit::record_item item(kind type, std::string_view key, std::string_view section = {}) {
            const auto *found = find(type, key, section);
            CAPTURE(key);
            REQUIRE(found != nullptr);
            return *found;
        }

        [[nodiscard]] kit::record_item within(kind type, const kit::rect &area, usize index = 0) {
            for (const auto &part : record().items()) {
                if (part.kind == type && part.bounds.min.x >= area.min.x - 0.5f &&
                  part.bounds.max.x <= area.max.x + 0.5f && part.bounds.min.y >= area.min.y - 0.5f &&
                  part.bounds.max.y <= area.max.y + 0.5f) {
                    if (index == 0) {
                        return part;
                    }
                    --index;
                }
            }
            FAIL("Missing control in row");
            return {};
        }

        [[nodiscard]] kit::record_item number(std::string_view key, usize axis, std::string_view section = TRANSFORM) {
            return within(kind::NUMBER_FIELD, item(kind::PROPERTY_ROW, key, section).bounds, axis);
        }

        void add(const std::string &object, std::string_view type) {
            (void) editor.ok("component.add", core::json::object({{"entity", object}, {"type", type}}));
        }

        void add_both(std::string_view type) {
            add(first, type);
            add(last, type);
        }

        void enter(u32 id, const char *text, ImGuiKey finish = ImGuiKey_Enter) {
            editor_ui_test::activate_text_field(id);
            refresh();
            kit_test::type_text(text);
            draw();
            kit_test::key(finish, true);
            draw();
            kit_test::key(finish, false);
            draw();
        }

        void mouse(math::vec2 at, bool down) {
            scope.set_mouse(at, down);
            draw();
        }

        void press(u32 id) {
            draw(id);
            draw();
        }

        void menu(const kit::rect &area, std::string_view choice) {
            editor_ui_test::right_click_row(area.min + math::vec2(60.0f, 11.0f), [&] { draw(); });
            press(item(kind::MENU_ITEM, choice).id);
        }

        template <typename ValueType>
        void set(const std::string &object, std::string_view path, const ValueType &value) {
            (void) editor.ok("component.set", core::json::object({
              {"entity", object}, {"path", path}, {"value", value},
            }));
        }

        void colours(std::string_view form) {
            add_both("sprite");
            set(first, "sprite.colour", core::json::array({0, 1, 0, 0.25}));
            set(last, "sprite.colour", core::json::array({0, 0, 1, 0.75}));
            (void) editor.ok("editor.preferences.set", core::json::object({{"colourForm", form}}));
            select();
            refresh();
        }

        [[nodiscard]] core::json::document get(const std::string &object, std::string_view path) {
            const auto result = editor.ok("component.get", core::json::object({{"entity", object}, {"path", path}}));
            return core::json::document::from_value(result.root()["value"]);
        }

        void start() {
            (void) editor.ok("play.start");
            select();
            refresh();
        }
    };
}

TEST_SUITE("editor/ui/inspector_selection") {
    using namespace selection_test;

    TEST_CASE("inspector_selection - only shared sections and their exact omission counts appear") {
        inspector view = {};
        view.add(view.first, "camera");
        view.select();
        view.refresh();
        const auto labels = [&](std::string_view label) {
            for (const auto &part : view.record().items()) {
                if (view.record().text_of(part) == label) {
                    return true;
                }
            }
            return false;
        };
        CHECK(view.title() == "2 objects");
        CHECK(view.panel.components_drawn() == 1);
        CHECK(labels("1 component not on all objects"));
        view.add(view.last, "light");
        view.refresh();
        CHECK(view.find(kind::SECTION, LIGHT) == nullptr);
        CHECK(labels("2 components not on all objects"));
        inspector_selection selection = {};
        u64 scope = 0;
        REQUIRE(selection.prepare(view.editor.context(), scope));
        CHECK(selection.names().find("Light") != std::string_view::npos);
        CHECK(selection.names().find("Camera") != std::string_view::npos);
        view.add(view.first, "light");
        view.refresh();
        CHECK(view.find(kind::SECTION, LIGHT) != nullptr);
        CHECK(view.panel.components_drawn() == 2);
        CHECK(labels("1 component not on all objects"));
        view.add(view.last, "camera");
        view.refresh();
        CHECK_FALSE(labels("1 component not on all objects"));
        CHECK(view.panel.components_drawn() == 3);
    }

    TEST_CASE("inspector_selection - collapsed sections survive selection and Play boundaries") {
        inspector view = {};
        view.select();
        view.refresh();
        const auto header = view.item(kind::SECTION, TRANSFORM).id;
        REQUIRE(view.find(kind::PROPERTY_ROW, "/position", TRANSFORM) != nullptr);
        view.draw(header);
        const auto collapsed = [&] {
            view.refresh();
            CHECK(view.item(kind::SECTION, TRANSFORM).id == header);
            CHECK(view.find(kind::PROPERTY_ROW, "/position", TRANSFORM) == nullptr);
        };
        collapsed();
        view.editor.context().selection().set(std::array{guid(view.last), guid(view.first)});
        collapsed();
        view.start();
        collapsed();
        (void) view.editor.ok("play.stop");
        collapsed();
        view.editor.context().selection().set(std::array{guid(view.first)});
        collapsed();
        view.draw(header);
        view.refresh();
        CHECK(view.find(kind::PROPERTY_ROW, "/position", TRANSFORM) != nullptr);
    }

    TEST_CASE("inspector_selection - Play keeps survivors when the primary or a secondary dies") {
        inspector view = {};
        view.start();
        auto &scene = view.editor.scene();
        std::string gone = view.first;
        std::string kept = view.last;
        SUBCASE("primary") {
            gone = view.last;
            kept = view.first;
        }
        SUBCASE("secondary") {}
        REQUIRE(scene.destroy_now(scene.find_guid(guid(gone))).has_value());
        view.refresh();
        CHECK(view.title() == "1 object");
        CHECK(view.find(kind::PROPERTY_ROW, "/position", TRANSFORM) != nullptr);
        view.draw(view.item(kind::CHECKBOX, inspector_panel::ENABLED_KEY).id);
        CHECK_FALSE(scene.is_enabled(scene.find_guid(guid(kept))));
        REQUIRE(scene.destroy_now(scene.find_guid(guid(kept))).has_value());
        view.refresh();
        REQUIRE(view.record().find("empty") != nullptr);
        CHECK(view.record().text_of(*view.record().find("empty")) == "The selected objects no longer exist.");
        (void) view.editor.ok("play.stop");
        view.select();
        view.refresh();
        CHECK(view.title() == "2 objects");
        CHECK(view.editor.scene().is_enabled(view.editor.scene().find_guid(guid(kept))));
    }

    TEST_CASE("inspector_selection - an unrelated spawn keeps a Play draft but changed targets retire it") {
        inspector view = {};
        view.start();
        auto &context = view.editor.context();
        auto &scene = view.editor.scene();
        inspector_selection selection = {};
        u64 scope = 0;
        REQUIRE(selection.prepare(context, scope));
        const auto start = scope;
        const auto field = view.number("/position", 0).id;
        const auto id = scene.ids().localTransform;
        auto *values = selection.read(context, id);
        REQUIRE(values != nullptr);
        values->draft.path = "pending";
        const auto spare = scene.create_entity(core::string_id("Unrelated"));
        REQUIRE(spare.has_value());
        REQUIRE(selection.prepare(context, scope));
        CHECK(scope == start);
        REQUIRE(selection.read(context, id) != nullptr);
        CHECK(selection.read(context, id)->draft.path == "pending");
        view.draw();
        CHECK(view.number("/position", 0).id == field);
        SUBCASE("new primary") {
            context.selection().set(std::array{guid(view.last), guid(view.first)});
        }
        SUBCASE("same primary with a different companion") {
            context.selection().set(std::array{scene.guid_of(spare.value()).value(), guid(view.last)});
        }
        REQUIRE(selection.prepare(context, scope));
        CHECK(scope != start);
        REQUIRE(selection.read(context, id) != nullptr);
        CHECK(selection.read(context, id)->draft.path.empty());
        view.draw();
        CHECK(view.number("/position", 0).id != field);
        (void) view.editor.ok("play.stop");
    }

    TEST_CASE("inspector_selection - a reused GUID is a new target even with the same primary") {
        inspector view = {};
        view.select();
        auto &scene = view.editor.scene();
        auto &context = view.editor.context();
        inspector_selection selection = {};
        u64 scope = 0;
        REQUIRE(selection.prepare(context, scope));
        const auto start = scope;
        const auto original = scene.find_guid(guid(view.first));
        REQUIRE(scene.destroy_now(original).has_value());
        const auto replacement = scene.create_entity(core::string_id("Replacement"));
        REQUIRE(replacement.has_value());
        REQUIRE(replacement.value() != original);
        REQUIRE(scene.set_guid(replacement.value(), guid(view.first)).has_value());
        REQUIRE(selection.prepare(context, scope));
        CHECK(scope != start);
        CHECK(selection.primary() == guid(view.last));
    }

    TEST_CASE("inspector_selection - Play reads the next section after a write but refuses stale edits") {
        inspector view = {};
        view.add_both("light");
        view.start();
        auto &context = view.editor.context();
        inspector_selection selection = {};
        u64 scope = 0;
        REQUIRE(selection.prepare(context, scope));
        const auto revision = context.revision();
        (void) view.editor.ok("component.set", core::json::object({
          {"entity", view.last}, {"path", "light.lightData.intensity"}, {"value", 12},
        }));
        REQUIRE(context.revision() != revision);
        const auto id = context.scene().ids().localTransform;
        auto *values = selection.read(context, id);
        REQUIRE(values != nullptr);
        CHECK(values->samples.size() == 2);
        values->replace("conjure.scene.local_transform.position", "/position", core::json::array({8, 0, 0}));
        selection.apply(context, id);
        selection.set_enabled(context, false);
        selection.set_layer(context, 2);
        for (const auto &object : {view.first, view.last}) {
            const auto entity = context.scene().find_guid(guid(object));
            CHECK(context.scene().is_enabled(entity));
            CHECK(context.scene().layer_of(entity) == 0);
            CHECK(view.get(object, "transform.position").root()[0].as_f32() == 0.0f);
        }
        (void) view.editor.ok("play.stop");
    }

    TEST_CASE("inspector_selection - objects retain comparisons until an edit or their share of Play frames") {
        usize count = 0;
        u64 frames = 0;
        // Each full 250 objects add another fifteen frames.
        SUBCASE("fewer than 250 objects, fifteen frames") {
            count = 249;
            frames = 15;
        }
        SUBCASE("a thousand objects, seventy-five frames") {
            count = 1000;
            frames = 75;
        }
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        std::vector<core::uuid> ids = {};
        for (usize i = 0; i < count; ++i) {
            const auto created = editor.scene().create_entity(core::string_id("Cell"));
            REQUIRE(created.has_value());
            ids.push_back(editor.scene().guid_of(created.value()).value());
        }
        context.selection().set(ids);
        inspector_selection selection = {};
        u64 scope = 0;
        const auto cached = [&] {
            REQUIRE(selection.prepare(context, scope));
            auto *values = selection.read(context, editor.scene().ids().localTransform);
            REQUIRE(values != nullptr);
            REQUIRE(values->samples.size() == count);
            const bool retained = values->fields.contains("/position");
            (void) values->difference("/position");
            return retained;
        };
        CHECK_FALSE(cached());
        CHECK(cached());
        (void) editor.ok("play.start");
        context.selection().set(ids);
        editor.pump(2);
        CHECK_FALSE(cached());
        const auto frame = context.play().simulation_frame();
        for (u64 offset = 1; offset <= frames; ++offset) {
            CAPTURE(offset);
            editor.pump(1);
            REQUIRE(context.play().simulation_frame() == frame + offset);
            CHECK(cached() == (offset < frames));
        }
        (void) editor.ok("play.pause");
        CHECK_FALSE(cached());
        editor.pump(16);
        CHECK(cached());
        (void) editor.ok("entity.set_transform", core::json::object({
          {"entity", ids.front().to_string()}, {"position", core::json::array({1, 2, 3})},
        }));
        CHECK_FALSE(cached());
        (void) editor.ok("play.stop");
        context.selection().set(ids);
        CHECK_FALSE(cached());
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("inspector_selection - a script on one object alone is hidden and counted in either order") {
        inspector view = {};
        (void) view.editor.ok("script.attach", core::json::object({
          {"entity", view.last}, {"className", "Game.OnlyHere"},
        }));
        const auto check = [&] {
            view.refresh();
            CHECK(view.find(kind::SECTION, "conjure.scripting.script_component[0]") == nullptr);
            CHECK(view.title() == "2 objects");
            CHECK(std::ranges::any_of(view.record().items(), [&](const kit::record_item &item) {
                return view.record().text_of(item) == "1 component not on all objects";
            }));
        };
        view.select();
        check();
        view.editor.context().selection().set(std::array{guid(view.last), guid(view.first)});
        check();
    }
#endif

    TEST_CASE("inspector_selection - RGB text and paste preserve each alpha unless supplied") {
        inspector view = {};
        view.colours("hex");
        const auto before = view.editor.context().undo().cursor();
        const auto row = view.item(kind::PROPERTY_ROW, "/colour", SPRITE).bounds;
        bool explicitAlpha = false;
        SUBCASE("hex field") {
            view.enter(view.within(kind::TEXT_FIELD, row).id, "#ff0000");
        }
        SUBCASE("hex paste") {
            editor_ui_test::use_panel_clipboard("#ff0000");
            view.menu(row, "Paste");
        }
        SUBCASE("tuple paste") {
            editor_ui_test::use_panel_clipboard("rgba(1, 0, 0)");
            view.menu(row, "Paste");
        }
        SUBCASE("bytes paste") {
            editor_ui_test::use_panel_clipboard("rgba255(255, 0, 0)");
            view.menu(row, "Paste");
        }
        SUBCASE("HSV paste") {
            editor_ui_test::use_panel_clipboard("hsva(0, 100, 100)");
            view.menu(row, "Paste");
        }
        SUBCASE("JSON paste") {
            editor_ui_test::use_panel_clipboard("[1,0,0]");
            view.menu(row, "Paste");
        }
        SUBCASE("explicit alpha") {
            explicitAlpha = true;
            view.enter(view.within(kind::TEXT_FIELD, row).id, "#ff0000ff");
        }
        const auto check = [&] {
            for (const auto &object : {view.first, view.last}) {
                const auto next = view.get(object, "sprite.colour");
                CHECK(next.root()[0].as_f32() == 1.0f);
                CHECK(next.root()[1].as_f32() == 0.0f);
                CHECK(next.root()[2].as_f32() == 0.0f);
                const f32 alpha = object == view.first ? 0.25f : 0.75f;
                CHECK(next.root()[3].as_f32() == (explicitAlpha ? 1.0f : alpha));
            }
        };
        CHECK(view.editor.context().undo().cursor() == before + 1);
        check();
        (void) view.editor.ok("history.undo");
        CHECK(view.get(view.first, "sprite.colour").root()[1].as_f32() == 1.0f);
        CHECK(view.get(view.first, "sprite.colour").root()[3].as_f32() == 0.25f);
        CHECK(view.get(view.last, "sprite.colour").root()[2].as_f32() == 1.0f);
        CHECK(view.get(view.last, "sprite.colour").root()[3].as_f32() == 0.75f);
        (void) view.editor.ok("history.redo");
        check();
    }

    TEST_CASE("inspector_selection - the mixed swatch commits only moved channels across consecutive drags") {
        inspector view = {};
        view.colours("hsva");
        const auto depth = view.editor.context().undo().cursor();
        const auto row = view.item(kind::PROPERTY_ROW, "/colour", SPRITE).bounds;
        view.press(view.within(kind::COLOUR_SWATCH, row).id);
        const auto parts = [&] {
            const auto picker = view.item(kind::COLOUR_PICKER, "colour");
            return kit::arrange_colour_picker(picker.bounds.min, true, true, true, view.ui.kit().tokens());
        };
        const auto drag = [&](const kit::rect &area, bool cancel) {
            const auto from = area.min + (area.max - area.min) * 0.2f;
            const auto to = area.min + (area.max - area.min) * 0.6f;
            view.mouse(from, false);
            view.mouse(from, true);
            view.mouse(to, true);
            view.draw();
            if (cancel) {
                kit_test::key(ImGuiKey_Escape, true);
            }
            view.mouse(to, false);
            kit_test::key(ImGuiKey_Escape, false);
            view.refresh();
        };
        drag(parts().alpha, false);
        const auto a = view.get(view.first, "sprite.colour");
        const auto b = view.get(view.last, "sprite.colour");
        CHECK(a.root()[1].as_f32() == 1.0f);
        CHECK(b.root()[2].as_f32() == 1.0f);
        CHECK(a.root()[3].as_f32() == b.root()[3].as_f32());
        CHECK(a.root()[3].as_f32() == doctest::Approx(0.6f).epsilon(0.05f));
        CHECK(view.editor.context().undo().cursor() == depth + 1);
        SUBCASE("accept") {
            drag(parts().area, false);
            CHECK(view.editor.context().undo().cursor() == depth + 2);
            const auto colour = view.get(view.last, "sprite.colour");
            CHECK(colour.root()[3].as_f32() == b.root()[3].as_f32());
            CHECK(view.get(view.first, "sprite.colour").root()[0].as_f32() == colour.root()[0].as_f32());
            (void) view.editor.ok("history.undo");
        }
        SUBCASE("cancel") {
            drag(parts().area, true);
        }
        CHECK(view.editor.context().undo().cursor() == depth + 1);
        CHECK(view.get(view.first, "sprite.colour") == a);
        CHECK(view.get(view.last, "sprite.colour") == b);
        (void) view.editor.ok("history.undo");
        CHECK(view.get(view.first, "sprite.colour").root()[3].as_f32() == 0.25f);
        CHECK(view.get(view.last, "sprite.colour").root()[3].as_f32() == 0.75f);
    }

    TEST_CASE("inspector_selection - entering Y 120 then X 10 keeps the displayed branch and field focus") {
        inspector view = {};
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;   // as in the editor: Tab goes to every field
        view.select();
        view.refresh();
        const auto x = view.number("/rotation", 0).id;
        const auto y = view.number("/rotation", 1).id;
        const auto depth = view.editor.context().undo().cursor();
        view.enter(y, "120", ImGuiKey_Tab);
        view.refresh();     // the next field takes the focus a frame later, which ends this edit
        REQUIRE(view.number("/rotation", 0).id == x);
        CHECK(view.number("/rotation", 1).id == y);
        CHECK(view.record().text_of(view.number("/rotation", 1)) == "120 \xC2\xB0");
        view.enter(x, "10");
        const auto expected = math::quat(glm::radians(math::vec3(10.0f, 120.0f, 0.0f)));
        const auto check = [&] {
            for (const auto &object : {view.first, view.last}) {
                const auto pose = view.editor.scene().local_transform_of(view.editor.scene().find_guid(guid(object)));
                REQUIRE(pose.has_value());
                CHECK(math::same_rotation(pose->rotation, expected, 1.0e-5f));
            }
        };
        check();
        CHECK(view.editor.context().undo().cursor() == depth + 2);
        (void) view.editor.ok("history.undo");
        (void) view.editor.ok("history.undo");
        CHECK(view.get(view.first, "transform.rotation").root()[3].as_f32() == 1.0f);
        CHECK(view.get(view.last, "transform.rotation").root()[3].as_f32() == 1.0f);
        (void) view.editor.ok("history.redo");
        (void) view.editor.ok("history.redo");
        check();
    }

    TEST_CASE("inspector_selection - an angle typed for objects turned differently stays as typed for each") {
        inspector view = {};
        const auto half = glm::radians(20.0f);      // the first object starts at X 40, the last one at X 0
        view.set(view.first, "transform.rotation", core::json::array({std::sin(half), 0, 0, std::cos(half)}));
        view.select();
        view.refresh();
        const auto turned = [&](const std::string &object, const math::vec3 &degrees) {
            const auto pose = view.editor.scene().local_transform_of(view.editor.scene().find_guid(guid(object)));
            REQUIRE(pose.has_value());
            CHECK(math::same_rotation(pose->rotation, math::quat(glm::radians(degrees)), 1.0e-5f));
        };
        view.enter(view.number("/rotation", 1).id, "120");
        view.refresh();
        turned(view.first, {40.0f, 120.0f, 0.0f});
        turned(view.last, {0.0f, 120.0f, 0.0f});
        // -140, 60, 180 is the same rotation as the first one's. Read that way, Y would differ and X 10 turn it over.
        CHECK(view.record().text_of(view.number("/rotation", 1)) == "120 \xC2\xB0");
        view.enter(view.number("/rotation", 0).id, "10");
        turned(view.first, {10.0f, 120.0f, 0.0f});
        turned(view.last, {10.0f, 120.0f, 0.0f});
    }

    TEST_CASE("inspector_selection - quaternion axes are normalised from each original") {
        inspector view = {};
        view.set(view.first, "transform.rotation", core::json::array({0, 1, 0, 0}));
        (void) view.editor.ok("editor.preferences.set", core::json::object({{"rotationForm", "quaternion"}}));
        view.select();
        view.refresh();
        view.enter(view.number("/rotation", 0).id, "1");
        const auto first = view.get(view.first, "transform.rotation");
        const auto last = view.get(view.last, "transform.rotation");
        CHECK(first.root()[0].as_f32() == doctest::Approx(0.70710678f));
        CHECK(first.root()[1].as_f32() == doctest::Approx(0.70710678f));
        CHECK(first.root()[3].as_f32() == 0.0f);
        CHECK(last.root()[0].as_f32() == doctest::Approx(0.70710678f));
        CHECK(last.root()[1].as_f32() == 0.0f);
        CHECK(last.root()[3].as_f32() == doctest::Approx(0.70710678f));
    }

    TEST_CASE("inspector_selection - light settings must apply to every selected light") {
        inspector view = {};
        view.add_both("light");
        view.select();
        const auto check = [&](bool bothSpot, bool bothPoint) {
            view.refresh();
            const auto shown = [&](std::string_view path) {
                return view.find(kind::PROPERTY_ROW, path, LIGHT) != nullptr;
            };
            CHECK(shown("/lightData/direction") == bothSpot);
            CHECK(shown("/lightData/innerConeRadians") == bothSpot);
            CHECK(shown("/lightData/outerConeRadians") == bothSpot);
            CHECK(shown("/lightData/innerRange") == bothPoint);
            CHECK(shown("/lightData/intensity"));
        };
        view.set(view.first, "light.lightData.type", "SPOT");
        view.set(view.last, "light.lightData.type", "SPOT");
        check(true, false);
        view.set(view.first, "light.lightData.type", "POINT");
        check(false, false);
        view.set(view.last, "light.lightData.type", "POINT");
        check(false, true);
    }

    TEST_CASE("inspector_selection - rejected numbers leave mixed values alone then typing the primary applies it") {
        inspector view = {};
        view.add_both("light");
        constexpr std::string_view PATH = "light.lightData.intensity";
        view.set(view.first, PATH, 2);
        view.set(view.last, PATH, 5);
        view.select();
        view.refresh();
        const auto depth = view.editor.context().undo().cursor();
        const auto field = view.number("/lightData/intensity", 0, LIGHT).id;
        for (const char *bad : {"inf", "1e40"}) {
            view.enter(field, bad);
            CHECK(view.get(view.first, PATH).root().as_f32() == 2.0f);
            CHECK(view.get(view.last, PATH).root().as_f32() == 5.0f);
            CHECK(view.editor.context().undo().cursor() == depth);
        }
        view.enter(field, "5");
        CHECK(view.get(view.first, PATH).root().as_f32() == 5.0f);
        CHECK(view.editor.context().undo().cursor() == depth + 1);
    }

    TEST_CASE("inspector_selection - object and component ticks enable a partial set and then disable all") {
        inspector view = {};
        view.add_both("light");
        auto &context = view.editor.context();
        const auto id = editor::access::resolve_component_type(context.components(), LIGHT).value();
        bool component = false;
        SUBCASE("objects") {
            (void) view.editor.ok("entity.set_enabled", core::json::object({
              {"entity", view.first}, {"enabled", false},
            }));
        }
        SUBCASE("components") {
            component = true;
            (void) view.editor.ok("component.set_enabled", core::json::object({
              {"entity", view.first}, {"type", "light"}, {"enabled", false},
            }));
        }
        view.select();
        view.refresh();
        const auto enabled = [&](const std::string &object) {
            const auto target = context.scene().find_guid(guid(object));
            return component ? context.scene().world().is_component_enabled(target, id) :
              context.scene().is_enabled(target);
        };
        const auto toggle = [&] {
            const auto tick = component ? view.within(kind::CHECKBOX, view.item(kind::SECTION, LIGHT).bounds) :
              view.item(kind::CHECKBOX, inspector_panel::ENABLED_KEY);
            view.press(tick.id);
        };
        const auto depth = context.undo().cursor();
        REQUIRE_FALSE(enabled(view.first));
        REQUIRE(enabled(view.last));
        toggle();
        CHECK(enabled(view.first));
        CHECK(enabled(view.last));
        toggle();
        CHECK_FALSE(enabled(view.first));
        CHECK_FALSE(enabled(view.last));
        CHECK(context.undo().cursor() == depth + 2);
        (void) view.editor.ok("history.undo");
        CHECK(enabled(view.first));
        CHECK(enabled(view.last));
        (void) view.editor.ok("history.undo");
        CHECK_FALSE(enabled(view.first));
        CHECK(enabled(view.last));
    }

    TEST_CASE("inspector_selection - Layer adds only the missing component and undoes both changes together") {
        inspector view = {};
        view.add(view.first, "layer");
        view.set(view.first, "layer.index", 2);
        view.select();
        auto &context = view.editor.context();
        auto &scene = context.scene();
        inspector_selection selection = {};
        u64 scope = 0;
        REQUIRE(selection.prepare(context, scope));
        REQUIRE(selection.mixed_layer());
        const auto depth = context.undo().cursor();
        selection.set_layer(context, 3);
        CHECK(context.undo().cursor() == depth + 1);
        const auto a = scene.find_guid(guid(view.first));
        const auto b = scene.find_guid(guid(view.last));
        CHECK(scene.layer_of(a) == 3);
        CHECK(scene.layer_of(b) == 3);
        (void) view.editor.ok("history.undo");
        CHECK(scene.layer_of(a) == 2);
        CHECK_FALSE(scene.world().has_raw(b, scene.ids().layer));
        (void) view.editor.ok("history.redo");
        CHECK(scene.layer_of(a) == 3);
        CHECK(scene.layer_of(b) == 3);
    }

    TEST_CASE("inspector_selection - component menu disables copying and removes both in one step") {
        inspector view = {};
        view.add_both("light");
        view.select();
        view.refresh();
        auto &context = view.editor.context();
        const auto id = editor::access::resolve_component_type(context.components(), LIGHT).value();
        const auto depth = context.undo().cursor();
        const auto header = view.item(kind::SECTION, LIGHT);
        editor_ui_test::right_click_row(header.bounds.min + math::vec2(85.0f, 12.0f), [&] { view.draw(); });
        CHECK(view.item(kind::MENU_ITEM, inspector_panel::COPY_JSON_ITEM).has(kit::item_state_flags::DISABLED));
        const auto remove = view.item(kind::MENU_ITEM, inspector_panel::REMOVE_ITEM).id;
        const auto check = [&](bool present) {
            for (const auto &object : {view.first, view.last}) {
                const auto target = context.scene().find_guid(guid(object));
                CHECK(context.scene().world().has_raw(target, id) == present);
            }
        };
        SUBCASE("same targets") {
            view.press(remove);
            check(false);
            CHECK(context.undo().cursor() == depth + 1);
            (void) view.editor.ok("history.undo");
            check(true);
            (void) view.editor.ok("history.redo");
            check(false);
        }
        SUBCASE("selection changed with the menu open") {
            context.selection().set(std::array{guid(view.last)});
            view.press(remove);
            check(true);
            CHECK(context.undo().cursor() == depth);
        }
    }

    TEST_CASE("inspector_selection - refused groups preserve both objects and history") {
        inspector view = {};
        view.select();
        auto &context = view.editor.context();
        inspector_selection selection = {};
        u64 scope = 0;
        REQUIRE(selection.prepare(context, scope));
        const auto first = context.scene().find_guid(guid(view.first));
        const auto last = context.scene().find_guid(guid(view.last));
        SUBCASE("the second step is invalid") {
            const auto depth = context.undo().cursor();
            const std::array commands = {
                command_request{"entity.set_enabled", core::json::object({{"entity", view.first}, {"enabled", false}})},
                command_request{"component.set", core::json::object({
                  {"entity", view.last}, {"path", "transform.noSuchMember"}, {"value", 1},
                })},
            };
            entity_menu::edit_selection(context, "Invalid selection edit", commands);
            CHECK(context.undo().cursor() == depth);
        }
        SUBCASE("group cannot fit the history budget") {
            context.undo().set_size_limit(8);
            const auto depth = context.undo().cursor();
            selection.set_enabled(context, false);
            CHECK(context.undo().cursor() == depth);
        }
        SUBCASE("each step fits the history budget and the group does not") {
            selection.set_enabled(context, false);
            const undo_size size = undo_stack::size_of(*context.undo().entries().back());
            (void) view.editor.ok("history.undo");
            context.undo().set_size_limit(size.total() - 1);
            REQUIRE(selection.prepare(context, scope));
            const auto depth = context.undo().cursor();
            selection.set_enabled(context, false);
            CHECK(context.undo().cursor() == depth);
        }
        SUBCASE("the requested member is missing") {
            const auto id = context.scene().ids().localTransform;
            auto *values = selection.read(context, id);
            REQUIRE(values != nullptr);
            const auto depth = context.undo().cursor();
            values->replace("conjure.scene.local_transform.position", "/missing", core::json::array({2, 0, 0}));
            selection.apply(context, id);
            CHECK(view.get(view.first, "transform.position").root()[0].as_f32() == 0.0f);
            CHECK(view.get(view.last, "transform.position").root()[0].as_f32() == 0.0f);
            CHECK(context.undo().cursor() == depth);
        }
        CHECK(context.scene().is_enabled(first));
        CHECK(context.scene().is_enabled(last));
    }

    TEST_CASE("inspector_selection - prefab edits stay local and a default on the primary can reset both") {
        inspector view = {};
        (void) view.editor.ok("prefab.create", core::json::object({
          {"entity", view.first}, {"path", "prefabs/first"},
        }));
        const auto file = [&] {
            std::ifstream input(view.editor.project_directory() / "assets/prefabs/first.prefab.json", std::ios::binary);
            REQUIRE(input.good());
            return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
        };
        const auto original = file();
        REQUIRE_FALSE(original.empty());
        view.set(view.first, "transform.position", core::json::array({1, 2, 3}));
        view.select();
        view.refresh();
        for (const auto key : {inspector_panel::APPLY_PREFAB_KEY, inspector_panel::REVERT_PREFAB_KEY}) {
            const auto *button = view.record().find(key);
            REQUIRE(button != nullptr);
            CHECK(button->has(kit::item_state_flags::DISABLED));
        }
        const auto depth = view.editor.context().undo().cursor();
        view.menu(view.item(kind::PROPERTY_ROW, "/position", TRANSFORM).bounds, "Reset to default");
        CHECK(view.editor.context().undo().cursor() == depth + 1);
        CHECK(view.get(view.first, "transform.position").root()[0].as_f32() == 0.0f);
        CHECK(view.get(view.last, "transform.position").root()[0].as_f32() == 0.0f);
        (void) view.editor.ok("history.undo");
        CHECK(view.get(view.first, "transform.position").root()[0].as_f32() == 1.0f);
        view.refresh();
        view.enter(view.number("/position", 1).id, "7");
        for (const auto &object : {view.first, view.last}) {
            CHECK(view.get(object, "transform.position").root()[1].as_f32() == 7.0f);
        }
        CHECK(view.get(view.first, "transform.position").root()[2].as_f32() == 3.0f);
        CHECK(view.get(view.last, "transform.position").root()[2].as_f32() == 0.0f);
        CHECK(file() == original);
    }

    TEST_CASE("inspector_selection - changing UV X keeps both original widths and untargeted corners") {
        inspector view = {};
        view.add_both("sprite");
        constexpr std::string_view PATH = "sprite.uvRect";
        view.set(view.first, PATH, core::json::array({0.25, 0.25, 0.5, 0.75}));
        view.set(view.last, PATH, core::json::array({0, 0, 0.5, 1}));
        view.select();
        view.refresh();
        const auto depth = view.editor.context().undo().cursor();
        view.enter(view.number("/uvRect", 0, SPRITE).id, "0.125");
        CHECK(view.editor.context().undo().cursor() == depth + 1);
        const auto check = [&](const std::string &id, f32 x, f32 y, f32 right, f32 bottom) {
            const auto uv = view.get(id, PATH);
            REQUIRE(uv.root().size() == 4);
            CHECK(uv.root()[0].as_f32() == x);
            CHECK(uv.root()[1].as_f32() == y);
            CHECK(uv.root()[2].as_f32() == right);
            CHECK(uv.root()[3].as_f32() == bottom);
        };
        check(view.first, 0.125f, 0.25f, 0.375f, 0.75f);
        check(view.last, 0.125f, 0.0f, 0.625f, 1.0f);
        (void) view.editor.ok("history.undo");
        check(view.first, 0.25f, 0.25f, 0.5f, 0.75f);
        check(view.last, 0.0f, 0.0f, 0.5f, 1.0f);
    }

#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    TEST_CASE("inspector_selection - a rider sees Slide under Ride and Counter Slide only while sliding") {
        inspector view = {};
        constexpr std::string_view TYPE = "conjure.physics.character_controller";
        view.add(view.first, TYPE);
        view.editor.context().selection().set(std::array{guid(view.first)});
        view.refresh();
        const auto row = [&](std::string_view key) {
            return view.item(kind::PROPERTY_ROW, key, TYPE);
        };
        const auto toggle = [&](std::string_view key) {
            view.press(view.within(kind::CHECKBOX, row(key).bounds).id);
        };
        const auto slide = row("/slideOnMovingGround");
        CHECK(view.record().text_of(slide) == "Slide on Moving Ground");
        CHECK(row("/rideMovingGround").bounds.max.y <= slide.bounds.min.y);
        CHECK(slide.bounds.max.y <= row("/whenLeavingAPlatform").bounds.min.y);
        CHECK(view.find(kind::PROPERTY_ROW, "/counterSlide", TYPE) == nullptr);
        toggle("/slideOnMovingGround");
        const auto counter = row("/counterSlide");
        CHECK(view.record().text_of(counter) == "Counter Slide");
        CHECK(row("/slideOnMovingGround").bounds.max.y <= counter.bounds.min.y);
        CHECK(counter.bounds.max.y <= row("/whenLeavingAPlatform").bounds.min.y);
        constexpr std::string_view PATH = "character_controller.counterSlide";
        CHECK(view.get(view.first, PATH).root().as_f32() == 0.5f);
        view.enter(view.number("/counterSlide", 0, TYPE).id, "2");
        CHECK(view.get(view.first, PATH).root().as_f32() == 1.0f);
        view.enter(view.number("/counterSlide", 0, TYPE).id, "-1");
        CHECK(view.get(view.first, PATH).root().as_f32(-1.0f) == 0.0f);
        toggle("/rideMovingGround");
        CHECK(view.find(kind::PROPERTY_ROW, "/slideOnMovingGround", TYPE) == nullptr);
        CHECK(view.find(kind::PROPERTY_ROW, "/counterSlide", TYPE) == nullptr);
        toggle("/rideMovingGround");
        CHECK(view.find(kind::PROPERTY_ROW, "/counterSlide", TYPE) != nullptr);
        CHECK(view.get(view.first, PATH).root().as_f32(-1.0f) == 0.0f);
    }

    TEST_CASE("inspector_selection - each slide edit on two riders undoes in one step per setting") {
        inspector view = {};
        constexpr std::string_view TYPE = "conjure.physics.character_controller";
        constexpr std::string_view SLIDE = "character_controller.slideOnMovingGround";
        constexpr std::string_view COUNTER = "character_controller.counterSlide";
        view.add_both(TYPE);
        view.set(view.last, SLIDE, true);
        view.set(view.first, COUNTER, 0.25);
        view.set(view.last, COUNTER, 0.75);
        view.select();
        view.refresh();
        const auto check = [&](bool firstSlides, f32 first, f32 last) {
            CHECK(view.get(view.first, SLIDE).root().as_bool(!firstSlides) == firstSlides);
            CHECK(view.get(view.last, SLIDE).root().as_bool());
            CHECK(view.get(view.first, COUNTER).root().as_f32() == first);
            CHECK(view.get(view.last, COUNTER).root().as_f32() == last);
        };
        const auto depth = view.editor.context().undo().cursor();
        const auto row = view.item(kind::PROPERTY_ROW, "/slideOnMovingGround", TYPE);
        view.press(view.within(kind::CHECKBOX, row.bounds).id);
        CHECK(view.editor.context().undo().cursor() == depth + 1);
        check(true, 0.25f, 0.75f);
        view.enter(view.number("/counterSlide", 0, TYPE).id, "0.5");
        CHECK(view.editor.context().undo().cursor() == depth + 2);
        check(true, 0.5f, 0.5f);
        (void) view.editor.ok("history.undo");
        check(true, 0.25f, 0.75f);
        (void) view.editor.ok("history.undo");
        check(false, 0.25f, 0.75f);
        (void) view.editor.ok("history.redo");
        (void) view.editor.ok("history.redo");
        check(true, 0.5f, 0.5f);
    }
#endif

    TEST_CASE("inspector_selection - partial boolean and flag ticks keep unrelated bits") {
        inspector view = {};
        const auto toggle = [&](u32 id) {
            const auto depth = view.editor.context().undo().cursor();
            view.press(id);
            CHECK(view.editor.context().undo().cursor() == depth + 1);
        };
        SUBCASE("ordinary tick") {
            view.add_both("camera");
            view.set(view.first, "camera.isMain", false);
            view.select();
            view.refresh();
            const auto tick = [&] {
                return view.within(kind::CHECKBOX, view.item(kind::PROPERTY_ROW, "/isMain").bounds);
            };
            toggle(tick().id);
            CHECK(view.get(view.first, "camera.isMain").root().as_bool());
            CHECK(view.get(view.last, "camera.isMain").root().as_bool());
            toggle(tick().id);
            CHECK_FALSE(view.get(view.first, "camera.isMain").root().as_bool(true));
            CHECK_FALSE(view.get(view.last, "camera.isMain").root().as_bool(true));
        }
#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
        SUBCASE("one of several flags") {
            view.add_both("rigid_body");
            constexpr std::string_view PATH = "rigid_body.flags";
            view.set(view.first, PATH, "LOCK_ROTATION");
            view.select();
            view.refresh();
            const auto sleeping = [&] {
                return view.item(kind::CHECKBOX, "ALLOW_SLEEPING", "conjure.physics.rigid_body");
            };
            toggle(sleeping().id);
            const auto first = view.get(view.first, PATH);
            CHECK(first.root().as_string().find("LOCK_ROTATION") != std::string_view::npos);
            CHECK(first.root().as_string().find("ALLOW_SLEEPING") != std::string_view::npos);
            CHECK(view.get(view.last, PATH).root().as_string() == "ALLOW_SLEEPING");
            toggle(sleeping().id);
            CHECK(view.get(view.first, PATH).root().as_string() == "LOCK_ROTATION");
            CHECK(view.get(view.last, PATH).root().as_string() == "NONE");
        }
#endif
    }

    TEST_CASE("inspector_selection - different material lists offer one whole-list reset and no indexed writes") {
        inspector view = {};
        constexpr std::string_view MESH = "conjure.renderer.mesh_renderer";
        view.add_both(MESH);
        const auto made = view.editor.ok("asset.create_material", core::json::object({{"path", "stone"}}));
        const std::string material(made.root()["uuid"].as_string());
        REQUIRE_FALSE(material.empty());
        constexpr std::string_view PATH = "mesh_renderer.materials[1]";
        view.set(view.first, PATH, material);
        view.select();
        view.refresh();
        const auto row = view.item(kind::PROPERTY_ROW, "/materials", MESH);
        CHECK(view.find(kind::PROPERTY_GROUP, "/materials", MESH) == nullptr);
        CHECK(view.find(kind::PROPERTY_ROW, "/materials/1", MESH) == nullptr);
        const auto depth = view.editor.context().undo().cursor();
        view.menu(row.bounds, "Reset to default");
        CHECK(view.get(view.first, PATH).root().is_null());
        CHECK(view.get(view.last, PATH).root().is_null());
        CHECK(view.editor.context().undo().cursor() == depth + 1);
        (void) view.editor.ok("history.undo");
        CHECK(view.get(view.first, PATH).root().as_string() == material);
        CHECK(view.get(view.last, PATH).root().is_null());
    }

    TEST_CASE("inspector_selection - clearing mixed slots also works with an empty primary") {
        inspector view = {};
        std::string target = {};
        std::string_view path = {};
        SUBCASE("asset") {
            view.add_both("sprite");
            (void) editor_test::write_tiny_png(view.editor.project_directory() / "assets" / "crate.png");
            const auto imported = view.editor.ok("asset.import", core::json::object({{"source", "crate.png"}}));
            target = imported.root()["uuid"].as_string();
            path = "sprite.texture";
        }
#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
        SUBCASE("object") {
            view.add_both("joint");
            target = view.editor.create_entity("Anchor");
            path = "joint.other";
        }
#endif
        REQUIRE_FALSE(target.empty());
        view.set(view.first, path, target);
        view.select();
        view.refresh();
        REQUIRE(view.get(view.last, path).root().is_null());
        const auto depth = view.editor.context().undo().cursor();
        const auto *clear = view.record().find("slot_clear");
        REQUIRE(clear != nullptr);
        view.press(clear->id);
        CHECK(view.get(view.first, path).root().is_null());
        CHECK(view.get(view.last, path).root().is_null());
        CHECK(view.editor.context().undo().cursor() == depth + 1);
        (void) view.editor.ok("history.undo");
        CHECK(view.get(view.first, path).root().as_string() == target);
        CHECK(view.get(view.last, path).root().is_null());
    }

    TEST_CASE("inspector_selection - Play edits both objects without pinning and Stop restores them") {
        inspector view = {};
        view.set(view.first, "transform.position", core::json::array({-1, 2, 3}));
        view.start();
        const auto *pin = view.record().find(inspector_panel::ENTITY_PIN_KEY);
        REQUIRE(pin != nullptr);
        CHECK(pin->has(kit::item_state_flags::DISABLED));
        view.press(pin->id);
        view.enter(view.number("/position", 0).id, "5");
        const auto check = [&](f32 x, f32 other) {
            const auto a = view.get(view.first, "transform.position");
            const auto b = view.get(view.last, "transform.position");
            CHECK(a.root()[0].as_f32() == x);
            CHECK(a.root()[1].as_f32() == 2.0f);
            CHECK(b.root()[0].as_f32() == other);
            CHECK(b.root()[1].as_f32() == 0.0f);
        };
        check(5.0f, 5.0f);
        CHECK(view.editor.context().play().persisted().empty());
        (void) view.editor.ok("play.stop");
        check(-1.0f, 0.0f);
    }

    TEST_CASE("inspector_selection - a mixed text edit and a primary enum choice each undo once") {
        inspector view = {};
        std::string_view path = {};
        std::string_view initial = {};
        std::string_view primary = {};
        std::string_view expected = {};
        const auto depth = [&] { return view.editor.context().undo().cursor(); };
        auto start = depth();
        SUBCASE("tag") {
            constexpr std::string_view TAG = "conjure.scene.tag";
            view.add_both(TAG);
            path = "conjure.scene.tag.value";
            initial = "enemy";
            primary = "friend";
            expected = "neutral";
            view.set(view.first, path, initial);
            view.set(view.last, path, primary);
            view.select();
            view.refresh();
            start = depth();
            const auto row = view.item(kind::PROPERTY_ROW, "/value", TAG);
            view.enter(view.within(kind::TEXT_FIELD, row.bounds).id, "neutral");
        }
        SUBCASE("choose the primary's projection again") {
            view.add_both("camera");
            path = "camera.cameraData.projection";
            initial = "ORTHOGRAPHIC";
            primary = "PERSPECTIVE";
            expected = primary;
            view.set(view.first, path, initial);
            view.select();
            view.refresh();
            start = depth();
            const auto row = view.item(kind::PROPERTY_ROW, "/cameraData/projection");
            view.press(view.within(kind::DROPDOWN, row.bounds).id);
            u32 choice = 0;
            for (const auto &item : view.record().items()) {
                if (item.kind == kind::LIST_ROW && view.record().text_of(item) == "Perspective") {
                    choice = item.id;
                }
            }
            REQUIRE(choice != 0);
            view.press(choice);
        }
        CHECK(depth() == start + 1);
        CHECK(view.get(view.first, path).root().as_string() == expected);
        CHECK(view.get(view.last, path).root().as_string() == expected);
        (void) view.editor.ok("history.undo");
        CHECK(depth() == start);
        CHECK(view.get(view.first, path).root().as_string() == initial);
        CHECK(view.get(view.last, path).root().as_string() == primary);
    }

    TEST_CASE("inspector_selection - position drags commit once on release and never after a target change") {
        inspector view = {};
        view.set(view.first, "transform.position", core::json::array({-1, 2, 3}));
        const std::string third = view.editor.create_entity("Third");
        view.select();
        view.refresh();
        auto &context = view.editor.context();
        const auto depth = context.undo().cursor();
        const auto x = [&](const std::string &id) {
            return view.get(id, "transform.position").root()[0].as_f32();
        };
        const auto hold = [&] {
            const auto box = view.number("/position", 0).bounds;
            const auto from = (box.min + box.max) * 0.5f;
            view.mouse(from, false);
            view.mouse(from, true);
            for (const f32 distance : {20.0f, 40.0f, 60.0f}) {
                view.mouse(from + math::vec2(distance, 0.0f), true);
            }
            return from + math::vec2(60.0f, 0.0f);
        };
        const auto end = hold();
        CHECK(context.undo().cursor() == depth);
        CHECK(x(view.first) == -1.0f);
        CHECK(x(view.last) == 0.0f);
        SUBCASE("two releases undo and redo independently") {
            view.mouse(end, false);
            const auto one = x(view.last);
            REQUIRE(one > 0.0f);
            CHECK(x(view.first) == one);
            CHECK(context.undo().cursor() == depth + 1);
            for (int i = 0; i < editor_ui_test::DOUBLE_CLICK_PAUSE; ++i) {
                view.mouse(math::vec2(-1000.0f), false);
            }
            const auto next = hold();
            view.mouse(next, false);
            const auto two = x(view.last);
            REQUIRE(two > one);
            CHECK(x(view.first) == two);
            CHECK(context.undo().cursor() == depth + 2);
            (void) view.editor.ok("history.undo");
            CHECK(x(view.first) == one);
            CHECK(x(view.last) == one);
            (void) view.editor.ok("history.undo");
            CHECK(x(view.first) == -1.0f);
            CHECK(x(view.last) == 0.0f);
            (void) view.editor.ok("history.redo");
            CHECK(x(view.first) == one);
            CHECK(x(view.last) == one);
            (void) view.editor.ok("history.redo");
            CHECK(x(view.first) == two);
            CHECK(x(view.last) == two);
        }
        SUBCASE("Escape or change the selection while holding") {
            SUBCASE("Escape") {
                kit_test::key(ImGuiKey_Escape, true);
                view.draw();
                kit_test::key(ImGuiKey_Escape, false);
            }
            SUBCASE("change a companion") {
                context.selection().set(std::array{guid(third), guid(view.last)});
                view.draw();
            }
            view.mouse(end, false);
            CHECK(context.undo().cursor() == depth);
            CHECK(x(view.first) == -1.0f);
            CHECK(x(view.last) == 0.0f);
        }
        CHECK(view.get(view.first, "transform.position").root()[1].as_f32() == 2.0f);
        CHECK(x(third) == 0.0f);
    }

    TEST_CASE("inspector_selection - dropping a texture already on the primary changes the other sprite") {
        inspector view = {};
        view.add_both("sprite");
        (void) editor_test::write_tiny_png(view.editor.project_directory() / "assets" / "crate.png");
        const auto imported = view.editor.ok("asset.import", core::json::object({{"source", "crate.png"}}));
        const std::string asset(imported.root()["uuid"].as_string());
        REQUIRE_FALSE(asset.empty());
        constexpr std::string_view PATH = "sprite.texture";
        view.set(view.last, PATH, asset);
        view.select();
        view.refresh();
        const auto depth = view.editor.context().undo().cursor();
        const auto slot = view.within(kind::ASSET_SLOT, view.item(kind::PROPERTY_ROW, "/texture", SPRITE).bounds);
        const auto size = editor_ui_test::PANEL_SIZE;
        editor_ui_test::drop_asset(view.editor, view.panel, view.scope, asset, slot.bounds.centre(), {size.x, size.y});
        CHECK(view.get(view.first, PATH).root().as_string() == asset);
        CHECK(view.get(view.last, PATH).root().as_string() == asset);
        CHECK(view.editor.context().undo().cursor() == depth + 1);
        (void) view.editor.ok("history.undo");
        CHECK(view.get(view.first, PATH).root().is_null());
        CHECK(view.get(view.last, PATH).root().as_string() == asset);
    }

    TEST_CASE("inspector_selection - losing one shared component discards only its own draft") {
        inspector view = {};
        view.add_both("light");
        view.select();
        auto &context = view.editor.context();
        const auto id = editor::access::resolve_component_type(context.components(), LIGHT).value();
        const auto transform = context.scene().ids().localTransform;
        inspector_selection selection = {};
        u64 scope = 0;
        REQUIRE(selection.prepare(context, scope));
        REQUIRE(selection.read(context, id) != nullptr);
        REQUIRE(selection.read(context, transform) != nullptr);
        selection.read(context, id)->draft.path = "light.lightData.intensity";
        selection.read(context, transform)->draft.path = "transform.position";
        (void) view.editor.ok("component.remove", core::json::object({
          {"entity", view.first}, {"type", "light"},
        }));
        REQUIRE(selection.prepare(context, scope));
        CHECK_FALSE(selection.common(id));
        CHECK(selection.read(context, id) == nullptr);
        (void) view.editor.ok("history.undo");
        REQUIRE(selection.prepare(context, scope));
        REQUIRE(selection.common(id));
        REQUIRE(selection.read(context, id) != nullptr);
        CHECK(selection.read(context, id)->draft.path.empty());
        REQUIRE(selection.read(context, transform) != nullptr);
        CHECK(selection.read(context, transform)->draft.path == "transform.position");
    }

#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    TEST_CASE("inspector_selection - joint rows use every root kind and partner") {
        inspector view = {};
        view.add_both("joint");
        view.select();
        const auto check = [&](bool world, bool body, bool distance) {
            view.refresh();
            const auto shown = [&](std::string_view key) {
                return view.find(kind::PROPERTY_ROW, key, "conjure.physics.joint") != nullptr;
            };
            CHECK(shown("/other"));
            CHECK(shown("/worldOffset") == world);
            CHECK(shown("/otherAnchor") == body);
            CHECK(shown("/maximumLength") == distance);
        };
        view.set(view.last, "joint.kind", "DISTANCE");
        check(false, false, false);
        view.set(view.first, "joint.kind", "DISTANCE");
        check(true, false, true);
        const auto anchor = view.editor.create_entity("Anchor");
        view.set(view.first, "joint.other", anchor);
        check(false, false, true);
        view.set(view.last, "joint.other", anchor);
        check(false, true, true);
    }
#endif

    TEST_CASE("inspector_selection - a count cannot rename either selection member") {
        inspector view = {};
        view.select();
        view.refresh();
        const auto depth = view.editor.context().undo().cursor();
        const auto *name = view.record().find("##name");
        REQUIRE(name != nullptr);
        CHECK(name->fill == kit::colour_token::CLEAR);
        CHECK(name->text == kit::colour_token::MUTED);
        view.enter(name->id, "Replacement");
        CHECK(view.title() == "2 objects");
        CHECK(view.editor.context().undo().cursor() == depth);
        const auto &scene = view.editor.scene();
        CHECK(scene.name_of(scene.find_guid(guid(view.first))).view() == "A");
        CHECK(scene.name_of(scene.find_guid(guid(view.last))).view() == "B");
        const auto *add = view.record().find(inspector_panel::ADD_COMPONENT_KEY);
        REQUIRE(add != nullptr);
        CHECK(add->has(kit::item_state_flags::DISABLED));
    }

    TEST_CASE("inspector_selection - a value menu cannot copy a single colour or paste after selection changes") {
        inspector view = {};
        const std::string third = view.editor.create_entity("Third");
        view.add(third, "sprite");
        view.colours("hex");
        constexpr std::string_view PATH = "sprite.colour";
        const auto first = view.get(view.first, PATH);
        const auto last = view.get(view.last, PATH);
        const auto spare = view.get(third, PATH);
        const auto depth = view.editor.context().undo().cursor();
        editor_ui_test::use_panel_clipboard("#ff0000");
        const auto row = view.item(kind::PROPERTY_ROW, "/colour", SPRITE).bounds;
        editor_ui_test::right_click_row(row.min + math::vec2(60.0f, 11.0f), [&] { view.draw(); });
        CHECK(view.item(kind::MENU_ITEM, "Copy As").has(kit::item_state_flags::DISABLED));
        const auto paste = view.item(kind::MENU_ITEM, "Paste");
        REQUIRE_FALSE(paste.has(kit::item_state_flags::DISABLED));
        view.editor.context().selection().set(std::array{guid(third), guid(view.last)});
        view.press(paste.id);
        CHECK(view.editor.context().undo().cursor() == depth);
        CHECK(view.get(view.first, PATH) == first);
        CHECK(view.get(view.last, PATH) == last);
        CHECK(view.get(third, PATH) == spare);
    }

    TEST_CASE("inspector_selection - an uncached read cannot cross a scene or Play boundary") {
        inspector view = {};
        view.select();
        auto &context = view.editor.context();
        inspector_selection selection = {};
        u64 scope = 0;
        REQUIRE(selection.prepare(context, scope));
        const auto transform = context.scene().ids().localTransform;
        SUBCASE("another scene") {
            (void) view.editor.ok("scene.new", core::json::object({{"name", "Next"}, {"discard", true}}));
            CHECK(selection.read(context, transform) == nullptr);
            CHECK_FALSE(selection.prepare(context, scope));
        }
        SUBCASE("pause and Stop") {
            view.start();
            REQUIRE(selection.prepare(context, scope));
            const auto previous = scope;
            (void) view.editor.ok("play.pause");
            CHECK(selection.read(context, transform) == nullptr);
            REQUIRE(selection.prepare(context, scope));
            CHECK(scope != previous);
            (void) view.editor.ok("play.stop");
            CHECK(selection.read(context, transform) == nullptr);
        }
    }
}
