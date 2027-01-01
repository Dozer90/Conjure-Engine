#include "conjure/testing/doctest.h"

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING

#include "editor_test_support.h"

#include "kit/support/kit_test_support.h"
#include "ui/draw_test_support.h"
#include "ui/panel_test_support.h"

#include "editor/kit/edit_session.h"
#include "editor/ui/copy_name_menu.h"
#include "editor/ui/panels/inspector_selection.h"

#include "conjure/core/json/document.h"
#include "conjure/core/json/json.h"
#include "conjure/core/math.h"
#include "conjure/core/string_id.h"
#include "conjure/core/uuid.h"
#include "conjure/ecs/world.h"
#include "conjure/editor/kit/kit.h"
#include "conjure/editor/persist_list.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/play_edit_log.h"
#include "conjure/editor/protocol/protocol_message.h"
#include "conjure/editor/selection_set.h"
#include "conjure/editor/ui/imgui_frame_scope.h"
#include "conjure/editor/ui/panels/inspector_panel.h"
#include "conjure/editor/ui/property_drawer.h"
#include "conjure/editor/undo_stack.h"
#include "conjure/scripting/native_api.h"
#include "conjure/scripting/script_class_registry.h"
#include "conjure/scripting/script_runtime.h"

#include <algorithm>
#include <array>
#include <format>
#include <functional>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

using namespace conjure;
using namespace conjure::editor;
using namespace conjure::editor::ui;

// The scripts several selected objects share, in the Inspector: which of them have a section, what its rows show, and
// what an edit writes on each object. test_inspector_selection.cpp has the same for the other components.

namespace inspector_scripts_test {
    using kind = kit::widget_kind;
    using value_kind = scripting::script_field_kind;

    constexpr std::string_view REFUSED = "Cannot edit this value on every selected object.";

    [[nodiscard]] core::uuid uuid_of(std::string_view text) {
        return core::uuid::parse(text).value();
    }

    [[nodiscard]] core::json::document parsed(std::string_view text) {
        return core::json::document::parse(text).value();
    }

    // A field as the code of its class declares it, its default and its attributes in JSON.
    struct field {
        std::string_view name = {};
        value_kind type = value_kind::INT32;
        std::string_view code = "0";
        std::string_view meta = "{}";
        value_kind element = value_kind::INT32;     // LIST only
    };

    [[nodiscard]] scripting::script_class_info declare(std::string_view name, std::initializer_list<field> fields) {
        scripting::script_class_info type = {};
        type.fullName = std::string(name);
        type.hash = scripting::script_name_hash(name);
        for (const field &declared : fields) {
            scripting::script_field_info info = {};
            info.name = std::string(declared.name);
            info.hash = scripting::script_name_hash(declared.name);
            info.kind = declared.type;
            info.elementKind = declared.element;
            info.defaultValue = parsed(declared.code);
            info.meta = parsed(declared.meta);
            type.fields.push_back(std::move(info));
        }
        return type;
    }

    [[nodiscard]] scripting::script_class_info mover(std::string_view name = "Game.Mover") {
        return declare(name, {{"Speed", value_kind::INT32, "5"}, {"Turn", value_kind::INT32, "2"}});
    }

    [[nodiscard]] scripting::script_class_info door() {
        return declare("Game.Door", {{"Width", value_kind::INT32, "1"}});
    }

    // Its field has the name of one of Mover's.
    [[nodiscard]] scripting::script_class_info lamp() {
        return declare("Game.Lamp", {{"Speed", value_kind::INT32, "3"}});
    }

    [[nodiscard]] scripting::script_class_info squad() {
        return declare("Game.Squad", {{"Items", value_kind::LIST, "[2,5,8]"}, {"Name", value_kind::STRING, "\"\""}});
    }

    // One script of an object and the values the object holds of it.
    struct scripted {
        std::string_view type = {};
        std::string_view fields = "{}";
    };

    using names = std::vector<std::string>;

    // The Inspector over a selection of scripted objects. The sections of scripts are counted from the top, and a
    // field is found by its name below its section, whichever place the script has on the last selected object.
    struct rig {
        editor_test::headless_editor editor = {};
        property_drawer_registry drawers = {};
        inspector_panel panel{drawers};
        imgui_frame_scope scope{editor_ui_test::display_size()};
        editor_test::ui_kit ui = {};

        [[nodiscard]] scripting::script_runtime &runtime() {
            return CONJURE_REQUIRE_NOT_NULL(editor.context().scripting());
        }

        // Makes these the loaded build's classes, and only these, as compiling the scripts does.
        void load(std::initializer_list<scripting::script_class_info> types) {
            auto &classes = runtime().classes_mutable();
            classes.begin_staging();
            for (const auto &type : types) {
                CONJURE_REQUIRE_OK(classes.stage_class(type));
            }
            classes.commit_staging();
        }

        void attach(const std::string &object, const scripted &script) {
            (void) editor.ok("script.attach", core::json::object({
              {"entity", object}, {"className", script.type}, {"fields", parsed(script.fields)},
            }));
        }

        [[nodiscard]] std::string make(std::string_view name, std::initializer_list<scripted> scripts) {
            const std::string object = editor.create_entity(name);
            for (const auto &script : scripts) {
                attach(object, script);
            }
            return object;
        }

        [[nodiscard]] std::array<std::string, 2> create_pair(std::initializer_list<scripted> scripts) {
            std::array<std::string, 2> objects = {make("First", scripts), make("Second", scripts)};
            std::ranges::sort(objects, {}, uuid_of);
            return objects;
        }

        void draw(u32 activate = 0) {
            editor_ui_test::draw_kit_panel(editor, panel, scope, activate);
        }

        void refresh() {
            draw();
            draw();
        }

        // The last one is the one the rows show.
        void select(std::initializer_list<std::string_view> objects) {
            std::vector<core::uuid> ids = {};
            for (const auto object : objects) {
                ids.push_back(uuid_of(object));
            }
            editor.context().selection().set(ids);
            refresh();
        }

        void play(std::initializer_list<std::string_view> objects) {
            (void) editor.ok("play.start");
            editor.pump(2);
            select(objects);
        }

        [[nodiscard]] const kit::frame_record &record() {
            return ui.kit().record();
        }

        [[nodiscard]] std::string text(const kit::record_item &item) {
            return std::string(record().text_of(item));
        }

        [[nodiscard]] bool shows(std::string_view text) {
            return std::ranges::any_of(record().items(), [&](const kit::record_item &item) {
                return record().text_of(item) == text;
            });
        }

        [[nodiscard]] std::vector<kit::record_item> sections() {
            std::vector<kit::record_item> found = {};
            for (const auto &item : record().items()) {
                if (item.kind == kind::SECTION && record().key_of(item).starts_with(SCRIPT_SECTION)) {
                    found.push_back(item);
                }
            }
            return found;
        }

        [[nodiscard]] names titles() {
            names found = {};
            for (const auto &item : sections()) {
                found.push_back(text(item));
            }
            return found;
        }

        // What the frame drew below the nth header of a script.
        [[nodiscard]] std::vector<kit::record_item> below(usize section) {
            std::vector<kit::record_item> found = {};
            usize seen = 0;
            bool inside = false;
            for (const auto &item : record().items()) {
                if (item.kind == kind::SECTION) {
                    inside = record().key_of(item).starts_with(SCRIPT_SECTION) && seen++ == section;
                } else if (inside) {
                    found.push_back(item);
                }
            }
            return found;
        }

        // The names of the rows, an item of a list as "Items/0".
        [[nodiscard]] names rows(usize section = 0) {
            constexpr std::string_view FIELDS = "/fields/";
            names found = {};
            for (const auto &item : below(section)) {
                const auto key = record().key_of(item);
                if (const auto at = key.find(FIELDS); item.kind == kind::PROPERTY_ROW && at != std::string_view::npos) {
                    found.emplace_back(key.substr(at + FIELDS.size()));
                }
            }
            return found;
        }

        [[nodiscard]] kit::record_item row(std::string_view name, usize section = 0) {
            const std::string key = std::format("/fields/{}", name);
            for (const auto &item : below(section)) {
                const bool value = item.kind == kind::PROPERTY_ROW || item.kind == kind::PROPERTY_GROUP;
                if (value && record().key_of(item).ends_with(key)) {
                    return item;
                }
            }
            FAIL("missing row ", key);
            return {};
        }

        [[nodiscard]] kit::record_item within(kind type, const kit::rect &area, usize index = 0) {
            for (const auto &item : record().items()) {
                if (item.kind == type && area.contains(item.bounds.centre()) && index-- == 0) {
                    return item;
                }
            }
            FAIL("missing control in a row");
            return {};
        }

        [[nodiscard]] kit::record_item control(
          kind type,
          std::string_view name,
          usize index = 0,
          usize section = 0
        ) {
            return within(type, row(name, section).bounds, index);
        }

        [[nodiscard]] kit::record_item number(std::string_view name, usize index = 0, usize section = 0) {
            return control(kind::NUMBER_FIELD, name, index, section);
        }

        // A button of a row or of the panel by its key. The first inside the area counts.
        [[nodiscard]] kit::record_item keyed(std::string_view key, const kit::rect &area) {
            for (const auto &item : record().items()) {
                if (record().key_of(item) == key && area.contains(item.bounds.centre())) {
                    return item;
                }
            }
            FAIL("missing ", key);
            return {};
        }

        [[nodiscard]] kit::record_item entry(std::string_view key) {
            for (const auto &item : record().items()) {
                if (item.kind == kind::MENU_ITEM && record().key_of(item) == key) {
                    return item;
                }
            }
            FAIL("missing menu item ", key);
            return {};
        }

        // The dash that stands for values that differ, seen in what was drawn: ten pixels across, and one high.
        [[nodiscard]] bool dashed(const kit::record_item &item) {
            const auto *window = editor_test::find_window_containing("Inspector/##panel_content");
            REQUIRE(window != nullptr);
            const auto token = item.kind == kind::CHECKBOX ?
              kit::colour_token::ACCENT_FILL_TEXT : kit::colour_token::FAINT;
            const auto mark = editor_test::drawn_in(window, ui.kit().tokens().colour(token), item.bounds);
            return mark.width() > 4.0f && mark.height() < 3.0f;
        }

        void press(u32 id) {
            draw(id);
            draw();
        }

        void key(ImGuiKey pressed) {
            kit_test::key(pressed, true);
            draw();
            kit_test::key(pressed, false);
            draw();
        }

        void enter(u32 id, const char *typed) {
            editor_ui_test::activate_text_field(id);
            refresh();
            kit_test::type_text(typed);
            draw();
            key(ImGuiKey_Enter);
        }

        void set(std::string_view name, const char *typed, usize index = 0, usize section = 0) {
            enter(number(name, index, section).id, typed);
        }

        void mouse(const math::vec2 &at, bool down) {
            scope.set_mouse(at, down);
            draw();
        }

        // Long enough for a tooltip.
        void rest(const math::vec2 &at) {
            for (int frame = 0; frame < 60; ++frame) {
                mouse(at, false);
            }
        }

        void open_menu(const math::vec2 &at) {
            editor_ui_test::right_click_row(at, [this] { draw(); });
        }

        void open_menu(const kit::record_item &shown) {
            const bool header = shown.kind == kind::SECTION;
            open_menu(shown.bounds.min + (header ? math::vec2(85.0f, 12.0f) : math::vec2(60.0f, 11.0f)));
        }

        void choose(const kit::record_item &shown, std::string_view item) {
            open_menu(shown);
            press(entry(item).id);
        }

        // Opens a list with its button and takes the choice with this text.
        void pick(u32 button, std::string_view choice) {
            press(button);
            u32 id = 0;
            for (const auto &item : record().items()) {
                if (id == 0 && item.kind == kind::LIST_ROW && text(item).find(choice) != std::string::npos) {
                    id = item.id;
                }
            }
            CAPTURE(choice);
            REQUIRE(id != 0);
            press(id);
        }

        [[nodiscard]] bool has_scripts(const std::string &object) {
            const auto &scene = editor.scene();
            return scene.world().has_raw(scene.find_guid(uuid_of(object)), runtime().script_component_id());
        }

        [[nodiscard]] core::json::document scripts(const std::string &object) {
            const auto got = editor.ok("component.get", core::json::object({{"entity", object}, {"path", "script"}}));
            return core::json::document::from_value(got.root()["value"]["scripts"]);
        }

        // What the object itself holds of its nth script: a field without an entry follows the code.
        [[nodiscard]] core::json::document own(const std::string &object, usize index = 0) {
            return core::json::document::from_value(scripts(object).root()[index]["fields"]);
        }

        [[nodiscard]] bool holds(const std::string &object, usize index, std::string_view fields) {
            const auto held = own(object, index);
            CAPTURE(held.to_string());
            return same_json_value(held.root(), parsed(fields).root());
        }

        [[nodiscard]] bool enabled(const std::string &object, usize index) {
            return scripts(object).root()[index]["enabled"].as_bool(true);
        }

        [[nodiscard]] names classes(const std::string &object) {
            const auto held = scripts(object);
            names found = {};
            for (const auto script : held.root()) {
                found.emplace_back(script["class"].as_string());
            }
            return found;
        }

        [[nodiscard]] scripting::script_entry_id entry_of(const std::string &object, usize index) {
            const auto ids = runtime().scripts_of(editor.scene().find_guid(uuid_of(object)));
            REQUIRE(index < ids.size());
            return ids[index];
        }

        [[nodiscard]] bool runs(const std::string &object, usize index) {
            return CONJURE_REQUIRE_NOT_NULL(runtime().entry(entry_of(object, index))).is_live();
        }

        // A value the game itself writes, which no command and no history knows of.
        void game_sets(const std::string &object, usize index, std::string_view name, std::string_view value) {
            CONJURE_REQUIRE_OK(runtime().set_field(
              entry_of(object, index), scripting::script_name_hash(name), parsed(value).root()
            ));
        }

        [[nodiscard]] usize steps() {
            return editor.context().undo().cursor();
        }

        void undo() {
            (void) editor.ok("history.undo");
            refresh();
        }

        void redo() {
            (void) editor.ok("history.redo");
            refresh();
        }

        [[nodiscard]] bool refused() {
            return editor.log().contains(core::log_level::WARN, REFUSED);
        }

        // What the line below the components counts, one a line in its tooltip, sorted here.
        [[nodiscard]] names hidden() {
            inspector_selection selection = {};
            u64 generation = 0;
            REQUIRE(selection.prepare(editor.context(), generation));
            const std::string all = selection.omitted_names(editor.context());
            names found = {};
            usize start = 0;
            while (start < all.size()) {
                const usize end = std::min(all.find('\n', start), all.size());
                found.push_back(all.substr(start, end - start));
                start = end + 1;
            }
            std::ranges::sort(found);
            return found;
        }
    };

    // True when the samples are the ones an earlier call read: it leaves a mark in them.
    [[nodiscard]] bool kept_samples(editor_context &context, inspector_selection &selection, usize count) {
        u64 generation = 0;
        REQUIRE(selection.prepare(context, generation));
        const script_key script = {.hash = scripting::script_name_hash("Game.Mover")};
        auto &values = CONJURE_REQUIRE_NOT_NULL(
          selection.read_script(context, script, std::string_view("/scripts/0/fields").size())
        );
        REQUIRE(values.samples.size() == count);
        const bool kept = values.samples.front().root().contains("Mark");
        values.samples.front().set("Mark", true);
        return kept;
    }

    [[nodiscard]] std::vector<core::uuid> many_movers(rig &view, usize count) {
        auto &scene = view.editor.scene();
        const auto fields = parsed(R"({"Speed":1})");
        std::vector<core::uuid> objects = {};
        for (usize index = 0; index < count; ++index) {
            const auto created = scene.create_entity(core::string_id("Cell"));
            REQUIRE(created.has_value());
            REQUIRE(view.runtime().add_script(created.value(), "Game.Mover", fields.root()).is_valid());
            objects.push_back(scene.guid_of(created.value()).value());
        }
        return objects;
    }
}

TEST_SUITE("editor/ui/panels/inspector_scripts") {
    using namespace inspector_scripts_test;

    TEST_CASE("inspector_scripts - a script at another place on each object is one section and each one's own edit") {
        rig view = {};
        view.load({mover(), door(), lamp()});
        const auto a = view.make("A", {{"Game.Door"}, {"Game.Mover"}});
        const auto b = view.make("B", {{"Game.Mover"}, {"Game.Lamp"}, {"Game.Door"}});
        const auto c = view.make("C", {{"Game.Mover"}, {"Game.Door"}});
        // The last selected object's order.
        view.select({a, b, c});
        CHECK(view.titles() == names{"Mover", "Door"});
        view.select({c, b, a});
        CHECK(view.titles() == names{"Door", "Mover"});
        CHECK(view.shows("1 component not on all objects"));
        const usize steps = view.steps();
        view.set("Speed", "8", 0, 1);
        const auto check = [&](std::string_view speed) {
            CHECK(view.holds(a, 1, speed));
            CHECK(view.holds(b, 0, speed));
            CHECK(view.holds(c, 0, speed));
            // Their neighbours, which stand where another object has the Mover.
            CHECK(view.holds(a, 0, "{}"));
            CHECK(view.holds(b, 1, "{}"));
            CHECK(view.holds(b, 2, "{}"));
            CHECK(view.holds(c, 1, "{}"));
        };
        check(R"({"Speed":8})");
        CHECK(view.steps() == steps + 1);
        view.undo();
        check("{}");
        CHECK(view.steps() == steps);
        view.redo();
        check(R"({"Speed":8})");
    }

    TEST_CASE("inspector_scripts - a second script one object lacks is hidden and counted while the first is shared") {
        rig view = {};
        view.load({mover(), mover("Game.Runner")});
        const auto a = view.make("A", {{"Game.Mover", R"({"Speed":1})"}, {"Game.Runner", R"({"Speed":2})"}});
        const auto b = view.make("B", {{"Game.Mover", R"({"Speed":3})"}});
        view.select({b, a});
        CHECK(view.titles() == names{"Mover"});
        CHECK(view.hidden() == names{"Runner"});
        view.select({a, b});
        CHECK(view.titles() == names{"Mover"});
        CHECK(view.shows("1 component not on all objects"));
        CHECK(view.hidden() == names{"Runner"});
        view.set("Speed", "8");
        CHECK(view.holds(a, 0, R"({"Speed":8})"));
        CHECK(view.holds(a, 1, R"({"Speed":2})"));
        CHECK(view.holds(b, 0, R"({"Speed":8})"));
    }

    TEST_CASE("inspector_scripts - two scripts on every object are two sections, the first with the first") {
        rig view = {};
        view.load({mover(), mover("Game.Runner"), door()});
        const auto a = view.make("A", {
          {"Game.Mover", R"({"Speed":1})"}, {"Game.Door"}, {"Game.Runner", R"({"Speed":2})"},
        });
        const auto b = view.make("B", {{"Game.Mover", R"({"Speed":3})"}, {"Game.Runner", R"({"Speed":4})"}});
        view.select({a, b});
        CHECK(view.titles() == names{"Mover", "Runner"});
        CHECK(view.hidden() == names{"Door"});
        view.set("Speed", "8", 0, 1);
        CHECK(view.holds(a, 0, R"({"Speed":1})"));
        CHECK(view.holds(a, 1, "{}"));
        CHECK(view.holds(a, 2, R"({"Speed":8})"));
        CHECK(view.holds(b, 0, R"({"Speed":3})"));
        CHECK(view.holds(b, 1, R"({"Speed":8})"));
        view.set("Speed", "7", 0, 0);
        CHECK(view.holds(a, 0, R"({"Speed":7})"));
        CHECK(view.holds(a, 2, R"({"Speed":8})"));
        CHECK(view.holds(b, 0, R"({"Speed":7})"));
        CHECK(view.holds(b, 1, R"({"Speed":8})"));
    }

    TEST_CASE("inspector_scripts - the quiet line counts and names each script that is not on every object") {
        rig view = {};
        view.load({mover(), door(), lamp()});
        const auto a = view.make("A", {{"Game.Lamp"}, {"Game.Mover"}});
        (void) view.editor.ok("component.add", core::json::object({{"entity", a}, {"type", "camera"}}));
        const auto b = view.make("B", {{"Game.Mover"}, {"Game.Door"}});
        const auto bare = view.make("Bare", {});
        SUBCASE("in either order") {
            SUBCASE("one") {
                view.select({a, b});
            }
            SUBCASE("the other") {
                view.select({b, a});
            }
            CHECK(view.titles() == names{"Mover"});
            CHECK(view.hidden() == names{"Camera", "Door", "Lamp"});
            constexpr std::string_view LINE = "3 components not on all objects";
            REQUIRE(view.shows(LINE));
            math::vec2 at = {};
            for (const auto &item : view.record().items()) {
                if (view.record().text_of(item) == LINE) {
                    at = item.bounds.centre();
                }
            }
            view.rest(at);
            CHECK(std::ranges::any_of(view.record().items(), [&](const kit::record_item &item) {
                const std::string shown = view.text(item);
                return shown.find("Camera") != std::string::npos && shown.find("Door") != std::string::npos &&
                  shown.find("Lamp") != std::string::npos;
            }));
        }
        SUBCASE("an object without any script") {
            view.select({b, bare});
            CHECK(view.titles().empty());
            CHECK(view.shows("2 components not on all objects"));
            CHECK(view.hidden() == names{"Door", "Mover"});
            view.select({bare, b});
            CHECK(view.titles().empty());
            CHECK(view.shows("2 components not on all objects"));
        }
        SUBCASE("two classes with the same fields are not the same script") {
            view.load({mover(), declare("Game.Runner", {
              {"Speed", value_kind::INT32, "5"}, {"Turn", value_kind::INT32, "2"},
            })});
            const auto one = view.make("One", {{"Game.Mover"}});
            const auto other = view.make("Other", {{"Game.Runner"}});
            view.select({one, other});
            CHECK(view.titles().empty());
            CHECK(view.hidden() == names{"Mover", "Runner"});
        }
    }

    TEST_CASE("inspector_scripts - a part-ticked box enables the script on every object, and the next click disables") {
        rig view = {};
        view.load({mover(), door()});
        const auto a = view.make("A", {{"Game.Door"}, {"Game.Mover"}});
        const auto b = view.make("B", {{"Game.Mover"}});
        (void) view.editor.ok("component.set_enabled", core::json::object({
          {"entity", a}, {"type", SCRIPT_SECTION}, {"script", 1}, {"enabled", false},
        }));
        view.select({a, b});
        // A script that is off is still the same script.
        REQUIRE(view.titles() == names{"Mover"});
        const auto box = [&] { return view.within(kind::CHECKBOX, view.sections().front().bounds); };
        const auto check = [&](bool first, bool last) {
            CHECK(view.enabled(a, 1) == first);
            CHECK(view.enabled(b, 0) == last);
            CHECK(view.enabled(a, 0));
        };
        check(false, true);
        CHECK(view.dashed(box()));
        const usize steps = view.steps();
        view.press(box().id);
        view.refresh();
        check(true, true);
        CHECK_FALSE(view.dashed(box()));
        CHECK(view.steps() == steps + 1);
        view.press(box().id);
        check(false, false);
        CHECK(view.steps() == steps + 2);
        view.undo();
        check(true, true);
        view.undo();
        check(false, true);
    }

    TEST_CASE("inspector_scripts - a Missing Script every object has takes no edit but Locate and Remove") {
        rig view = {};
        view.load({door()});
        const auto a = view.make("A", {{"Game.Door"}, {"Game.Gone", R"({"speed":1})"}});
        const auto b = view.make("B", {{"Game.Gone", R"({"speed":2,"turn":1})"}});
        const usize steps = view.steps();
        SUBCASE("its values") {
            view.select({a, b});
            CHECK(view.titles() == names{"Missing Script"});
            CHECK(view.hidden() == names{"Door"});
            // "turn" is on the last object alone.
            REQUIRE(view.rows() == names{"speed"});
            const auto speed = view.number("speed");
            CHECK(speed.has(kit::item_state_flags::DISABLED));
            view.enter(speed.id, "9");
            CHECK(view.holds(a, 1, R"({"speed":1})"));
            CHECK(view.holds(b, 0, R"({"speed":2,"turn":1})"));
            CHECK(view.steps() == steps);
        }
        SUBCASE("Locate") {
            view.select({a, b});
            const auto &locate = CONJURE_REQUIRE_NOT_NULL(view.record().find(inspector_panel::LOCATE_SCRIPT_KEY));
            CHECK_FALSE(locate.has(kit::item_state_flags::DISABLED));
            view.press(locate.id);
            CHECK(view.panel.take_locate_request() == scripting::script_name_hash("Game.Gone"));
        }
        SUBCASE("Remove") {
            view.select({a, b});
            view.press(CONJURE_REQUIRE_NOT_NULL(view.record().find(inspector_panel::REMOVE_SCRIPT_KEY)).id);
            CHECK(view.classes(a) == names{"Game.Door"});
            CHECK_FALSE(view.has_scripts(b));
            CHECK(view.steps() == steps + 1);
            view.undo();
            CHECK(view.classes(a) == names{"Game.Door", "Game.Gone"});
            CHECK(view.holds(a, 1, R"({"speed":1})"));
            CHECK(view.holds(b, 0, R"({"speed":2,"turn":1})"));
        }
        SUBCASE("on some objects it is only counted") {
            const auto c = view.make("C", {{"Game.Door"}});
            view.select({a, c});
            CHECK(view.titles() == names{"Door"});
            CHECK(view.hidden() == names{"Missing Script"});
        }
    }

    TEST_CASE("inspector_scripts - Remove takes the same class off every object and leaves their other scripts") {
        rig view = {};
        view.load({mover(), mover("Game.Runner"), lamp()});
        const auto a = view.make("A", {
          {"Game.Mover", R"({"Speed":1})"}, {"Game.Lamp"}, {"Game.Runner", R"({"Speed":2})"},
        });
        const auto b = view.make("B", {{"Game.Mover", R"({"Speed":3})"}, {"Game.Runner", R"({"Speed":4})"}});
        view.select({a, b});
        const usize steps = view.steps();
        REQUIRE(view.sections().size() == 2);
        view.choose(view.sections()[1], inspector_panel::REMOVE_ITEM);
        CHECK(view.classes(a) == names{"Game.Mover", "Game.Lamp"});
        CHECK(view.holds(a, 0, R"({"Speed":1})"));
        CHECK(view.classes(b) == names{"Game.Mover"});
        CHECK(view.holds(b, 0, R"({"Speed":3})"));
        CHECK(view.steps() == steps + 1);
        view.undo();
        CHECK(view.classes(a) == names{"Game.Mover", "Game.Lamp", "Game.Runner"});
        CHECK(view.holds(a, 2, R"({"Speed":2})"));
        CHECK(view.holds(b, 1, R"({"Speed":4})"));
    }

    TEST_CASE("inspector_scripts - a value of any kind shows the dash and is written to each object in one step") {
        rig view = {};
        view.load({declare("Game.Kit", {
          {"Count", value_kind::INT32},
          {"Far", value_kind::INT64},
          {"Weight", value_kind::FLOAT},
          {"Ratio", value_kind::DOUBLE},
          {"Size", value_kind::VEC2, "[0,0]"},
          {"Offset", value_kind::VEC3, "[0,0,0]"},
          {"Facing", value_kind::QUAT, "[0,0,0,1]"},
          {"Tint", value_kind::COLOR, "[1,1,1,1]"},
          {"Title", value_kind::STRING, "\"\"", R"({"category":"Extras"})"},
          {"Active", value_kind::BOOL, "false"},
          {"Mode", value_kind::ENUM, "12", R"({"enumNames":["Run","Walk"],"enumValues":[12,-7]})"},
          {"Sides", value_kind::ENUM, "0",
            R"({"enumNames":["None","Left","Right"],"enumValues":[0,1,8],"enumFlags":true})"},
        })});
        const auto a = view.make("A", {{"Game.Kit", R"({
          "Count":1,"Far":2,"Weight":0.25,"Ratio":0.5,"Size":[1,2],"Offset":[1,2,3],"Facing":[0,0,0,1],
          "Tint":[1,0,0,1],"Title":"one","Active":false,"Mode":12,"Sides":33
        })"}});
        const auto b = view.make("B", {{"Game.Kit", R"({
          "Count":4,"Far":5,"Weight":0.75,"Ratio":1.5,"Size":[3,4],"Offset":[4,5,6],"Facing":[1,0,0,0],
          "Tint":[0,1,0,1],"Title":"two","Active":true,"Mode":-7,"Sides":8
        })"}});
        view.select({a, b});
        REQUIRE(view.record().find("#category/Title") != nullptr);

        struct edit {
            std::string_view name = {};
            kind type = kind::NUMBER_FIELD;
            usize part = 0;
            std::string_view first = {};        // what each object holds after it
            std::string_view last = {};
            std::function<void(const kit::record_item &)> make = {};
        };
        const auto type = [&view](const char *typed) {
            return [&view, typed](const kit::record_item &item) { view.enter(item.id, typed); };
        };
        const auto click = [&view](const kit::record_item &item) { view.press(item.id); };
        // The last object's own mode, and a flag the last object lacks: 32 has no name, and 8 is the last one's alone.
        const auto walk = [&view](const kit::record_item &item) { view.pick(item.id, "Walk"); };
        const auto paste = [&view](const kit::record_item &item) {
            editor_ui_test::use_panel_clipboard("[0,0,1,1]");
            view.choose(item, PASTE_VALUE_ITEM);
        };
        const std::array edits = {
          edit{"Count", kind::NUMBER_FIELD, 0, "7", "7", type("7")},
          edit{"Far", kind::NUMBER_FIELD, 0, "9007199254740993", "9007199254740993", type("9007199254740993")},
          edit{"Weight", kind::NUMBER_FIELD, 0, "1.25", "1.25", type("1.25")},
          edit{"Ratio", kind::NUMBER_FIELD, 0, "2.5", "2.5", type("2.5")},
          edit{"Size", kind::NUMBER_FIELD, 1, "[1,9]", "[3,9]", type("9")},
          edit{"Offset", kind::NUMBER_FIELD, 0, "[9,2,3]", "[9,5,6]", type("9")},
          edit{"Facing", kind::NUMBER_FIELD, 0, "[0.5,0,0,1]", "[0.5,0,0,0]", type("0.5")},
          edit{"Tint", kind::PROPERTY_ROW, 0, "[0,0,1,1]", "[0,0,1,1]", paste},
          edit{"Title", kind::TEXT_FIELD, 0, "\"three\"", "\"three\"", type("three")},
          edit{"Active", kind::CHECKBOX, 0, "true", "true", click},
          edit{"Mode", kind::DROPDOWN, 0, "-7", "-7", walk},
          edit{"Sides", kind::CHECKBOX, 0, "33", "9", click},
        };
        for (const auto &made : edits) {
            CAPTURE(made.name);
            const auto before = std::array{view.own(a), view.own(b)};
            auto after = before;
            after[0].set(made.name, parsed(made.first));
            after[1].set(made.name, parsed(made.last));
            const auto check = [&](const std::array<core::json::document, 2> &expected) {
                CHECK(same_json_value(view.own(a).root(), expected[0].root()));
                CHECK(same_json_value(view.own(b).root(), expected[1].root()));
            };
            const auto item = made.type == kind::PROPERTY_ROW ?
              view.row(made.name) : view.control(made.type, made.name, made.part);
            if (made.type != kind::PROPERTY_ROW) {
                CHECK(view.dashed(item));
            }
            const usize steps = view.steps();
            made.make(item);
            check(after);
            CHECK(view.steps() == steps + 1);
            view.undo();
            check(before);
            view.redo();
            check(after);
        }
        CHECK_FALSE(view.refused());
    }

    TEST_CASE("inspector_scripts - an object field is cleared and chosen on every object and follows an Undo") {
        rig view = {};
        view.load({declare("Game.Holder", {{"Target", value_kind::ENTITY}})});
        const auto target = view.editor.create_entity("Door");
        const auto a = view.make("A", {{"Game.Holder"}});
        const auto b = view.make("B", {{"Game.Holder"}});
        const auto live = [&] { return view.editor.scene().find_guid(uuid_of(target)).to_u64(); };
        const auto held = [&](const std::string &object) { return view.own(object).root()["Target"].as_u64(1); };
        view.select({a});
        view.pick(view.control(kind::DROPDOWN, "Target").id, "Door");
        REQUIRE(held(a) == live());
        view.select({a, b});
        CHECK(view.dashed(view.control(kind::DROPDOWN, "Target")));
        // The last object's field is empty already.
        usize steps = view.steps();
        view.press(view.keyed("slot_clear", view.row("Target").bounds).id);
        CHECK(held(a) == 0);
        CHECK(view.holds(b, 0, "{}"));
        CHECK(view.steps() == steps + 1);
        view.undo();
        CHECK(held(a) == live());
        steps = view.steps();
        view.pick(view.control(kind::DROPDOWN, "Target").id, "Door");
        CHECK(held(a) == live());
        CHECK(held(b) == live());
        CHECK(view.steps() == steps + 1);
        // The object comes back under another handle, and both fields with it.
        (void) view.editor.ok("entity.destroy", core::json::object({{"entity", target}}));
        view.refresh();
        view.undo();
        CHECK(held(a) == live());
        CHECK(held(b) == live());
        const auto shown = view.control(kind::DROPDOWN, "Target");
        CHECK_FALSE(view.dashed(shown));
        CHECK(view.text(shown).find("Door") != std::string::npos);
        view.pick(shown.id, "None");
        CHECK(held(a) == 0);
        CHECK(held(b) == 0);
    }

    TEST_CASE("inspector_scripts - an asset field is cleared and chosen on every object") {
        rig view = {};
        (void) editor_test::write_silent_wav(view.editor.project_directory() / "assets" / "steps.wav", 0.1);
        const auto imported = view.editor.ok("asset.import", core::json::object({{"source", "steps.wav"}}));
        const std::string clip(imported.root()["uuid"].as_string());
        REQUIRE_FALSE(clip.empty());
        view.load({declare("Game.Walker", {
          {"Sound", value_kind::ASSET, "\"\"", R"({"assetType":"conjure.audio.clip"})"},
        })});
        const std::string fields = std::format(R"({{"Sound":"{}"}})", clip);
        const auto a = view.make("A", {{"Game.Walker", fields}});
        const auto b = view.make("B", {{"Game.Walker"}});
        view.select({a, b});
        const usize steps = view.steps();
        view.press(view.keyed("slot_clear", view.row("Sound").bounds).id);
        CHECK(view.holds(a, 0, R"({"Sound":""})"));
        CHECK(view.holds(b, 0, "{}"));
        CHECK(view.steps() == steps + 1);
        view.undo();
        CHECK(view.holds(a, 0, fields));
        view.pick(view.keyed("slot_list", view.row("Sound").bounds).id, "steps");
        CHECK(view.holds(a, 0, fields));
        CHECK(view.holds(b, 0, fields));
        CHECK(view.steps() == steps + 1);
    }

    TEST_CASE("inspector_scripts - an edit of several objects gives each what the same edit gives it alone") {
        rig view = {};
        view.load({declare("Game.Sums", {
          {"Count", value_kind::INT32},
          {"Far", value_kind::INT64},
          {"Weight", value_kind::FLOAT},
          {"Ratio", value_kind::DOUBLE},
          {"Held", value_kind::INT32, "0", R"({"min":0,"max":10})"},
          {"Share", value_kind::FLOAT, "0", R"({"min":0,"max":1})"},
          {"Items", value_kind::LIST, "[]"},
        })});
        constexpr std::string_view FIRST =
          R"({"Count":3,"Far":1,"Weight":0.5,"Ratio":0.5,"Held":2,"Share":0.25,"Items":[1,4]})";
        constexpr std::string_view LAST =
          R"({"Count":10,"Far":2,"Weight":6,"Ratio":2,"Held":9,"Share":0.75,"Items":[1,4]})";
        const auto a = view.make("A", {{"Game.Sums", FIRST}});
        const auto b = view.make("B", {{"Game.Sums", LAST}});
        const auto aloneA = view.make("Alone A", {{"Game.Sums", FIRST}});
        const auto aloneB = view.make("Alone B", {{"Game.Sums", LAST}});

        struct sum {
            std::string_view name = {};
            const char *typed = "";
            std::string_view member = {};       // of the values
            std::string_view first = {};
            std::string_view last = {};
        };
        for (const auto &made : std::array{
          sum{"Count", "— + 5", "/Count", "8", "15"},
          sum{"Count", "— * 2", "/Count", "16", "30"},
          sum{"Far", "9007199254740993", "/Far", "9007199254740993", "9007199254740993"},
          sum{"Weight", "— / 4", "/Weight", "0.125", "1.5"},
          sum{"Ratio", "— - 0.25", "/Ratio", "0.25", "1.75"},
          sum{"Held", "— + 5", "/Held", "7", "10"},
          sum{"Share", "— * 2", "/Share", "0.5", "1"},
          sum{"Items/0", "— + 1", "/Items", "[2,4]", "[2,4]"},
        }) {
            CAPTURE(made.name);
            CAPTURE(made.typed);
            view.select({a, b});
            view.set(made.name, made.typed);
            view.select({aloneA});
            view.set(made.name, made.typed);
            view.select({aloneB});
            view.set(made.name, made.typed);
            CHECK(same_json_value(view.own(a).root().at_pointer(made.member), parsed(made.first).root()));
            CHECK(same_json_value(view.own(b).root().at_pointer(made.member), parsed(made.last).root()));
            CHECK(same_json_value(view.own(a).root(), view.own(aloneA).root()));
            CHECK(same_json_value(view.own(b).root(), view.own(aloneB).root()));
        }
        // As a double, a long this large would end on the number before it.
        CHECK(view.own(a).root()["Far"] == parsed("9007199254740993").root());
        CHECK(view.own(b).root()["Far"] == parsed("9007199254740993").root());
    }

    TEST_CASE("inspector_scripts - a field that follows the code keeps doing so until an edit gives it another value") {
        rig view = {};
        view.load({mover()});
        const auto a = view.make("A", {{"Game.Mover"}});
        const auto b = view.make("B", {{"Game.Mover", R"({"Speed":8})"}});
        view.select({a, b});
        CHECK(view.dashed(view.number("Speed")));
        CHECK_FALSE(view.dashed(view.number("Turn")));
        const usize steps = view.steps();
        // The code's 5 is what A shows already, so it stores none. The two are the same to a person.
        view.set("Speed", "5");
        view.refresh();
        CHECK(view.holds(a, 0, "{}"));
        CHECK(view.holds(b, 0, R"({"Speed":5})"));
        CHECK_FALSE(view.dashed(view.number("Speed")));
        CHECK(view.steps() == steps + 1);
        // Turn was not edited and goes on following the code.
        view.set("Speed", "9");
        CHECK(view.holds(a, 0, R"({"Speed":9})"));
        CHECK(view.holds(b, 0, R"({"Speed":9})"));
        view.choose(view.row("Speed"), RESET_VALUE_ITEM);
        CHECK(view.holds(a, 0, "{}"));
        CHECK(view.holds(b, 0, "{}"));
        CHECK(view.steps() == steps + 3);
        view.refresh();
        CHECK(view.text(view.number("Speed")) == "5");
        view.undo();
        CHECK(view.holds(a, 0, R"({"Speed":9})"));
        CHECK(view.holds(b, 0, R"({"Speed":9})"));
    }

    TEST_CASE("inspector_scripts - an edit one object cannot take is written on none") {
        rig view = {};
        view.load({declare("Game.Sums", {{"Count", value_kind::INT32}, {"Far", value_kind::INT64}})});
        // 2^53: a sum past it could land on its neighbour.
        constexpr std::string_view FIRST = R"({"Count":0,"Far":9007199254740992})";
        constexpr std::string_view LAST = R"({"Count":5,"Far":5})";
        const auto a = view.make("A", {{"Game.Sums", FIRST}});
        const auto b = view.make("B", {{"Game.Sums", LAST}});
        view.select({a, b});
        const usize steps = view.steps();
        SUBCASE("a division by its zero") {
            view.set("Count", "10 / —");
        }
        SUBCASE("a sum past the exact whole numbers") {
            view.set("Far", "— + 1");
        }
        CHECK(view.holds(a, 0, FIRST));
        CHECK(view.holds(b, 0, LAST));
        CHECK(view.steps() == steps);
    }

    TEST_CASE("inspector_scripts - Play shows and edits the running values and Stop puts them back") {
        rig view = {};
        view.load({mover()});
        const auto a = view.make("A", {{"Game.Mover", R"({"Speed":1})"}});
        const auto b = view.make("B", {{"Game.Mover", R"({"Speed":1})"}});
        const usize steps = view.steps();
        view.play({a, b});
        REQUIRE(view.runs(a, 0));
        REQUIRE(view.runs(b, 0));
        CHECK(view.text(view.number("Speed")) == "1");
        // The number of the last object is read in every frame, the others are compared from time to time.
        view.game_sets(b, 0, "Speed", "7");
        view.refresh();
        CHECK(view.text(view.number("Speed")) == "7");
        view.editor.pump(static_cast<u32>(inspector_panel::OVERRIDE_RECOUNT_FRAMES));
        view.refresh();
        CHECK(view.dashed(view.number("Speed")));
        const auto speeds = [&] {
            return std::array{view.own(a).root()["Speed"].as_i64(), view.own(b).root()["Speed"].as_i64()};
        };
        view.set("Speed", "— + 1");
        CHECK(speeds() == std::array<i64, 2>{2, 8});
        view.refresh();
        view.choose(view.row("Speed"), RESET_VALUE_ITEM);
        CHECK(speeds() == std::array<i64, 2>{5, 5});
        view.press(view.within(kind::CHECKBOX, view.sections().front().bounds).id);
        CHECK_FALSE(view.enabled(a, 0));
        CHECK_FALSE(view.enabled(b, 0));
        CHECK(view.steps() == steps);
        (void) view.editor.ok("play.stop");
        CHECK(view.holds(a, 0, R"({"Speed":1})"));
        CHECK(view.holds(b, 0, R"({"Speed":1})"));
        CHECK(view.enabled(a, 0));
        CHECK(view.enabled(b, 0));
        CHECK(view.steps() == steps);
    }

    TEST_CASE("inspector_scripts - a list the game changed meanwhile keeps its items and refuses the edit") {
        rig view = {};
        view.load({squad()});
        const auto a = view.make("A", {{"Game.Squad"}});
        const auto b = view.make("B", {{"Game.Squad"}});
        view.play({a, b});
        REQUIRE(view.rows() == names{"Items/0", "Items/1", "Items/2", "Name"});
        // No frame of the game passes before the edit, so the lists on screen are the old ones.
        view.game_sets(a, 0, "Items", "[9,9]");
        const auto check = [&] {
            CHECK(same_json_value(view.own(a).root()["Items"], parsed("[9,9]").root()));
            CHECK(same_json_value(view.own(b).root()["Items"], parsed("[2,5,8]").root()));
            CHECK(view.refused());
        };
        SUBCASE("an item taken out") {
            view.press(view.keyed("remove_item", view.row("Items/0").bounds).id);
            check();
        }
        SUBCASE("an item typed") {
            view.set("Items/1", "6");
            check();
        }
        view.editor.pump(static_cast<u32>(inspector_panel::OVERRIDE_RECOUNT_FRAMES));
        view.refresh();
        CHECK(view.rows() == names{"Items", "Name"});
        (void) view.editor.ok("play.stop");
        CHECK(view.holds(a, 0, "{}"));
        CHECK(view.holds(b, 0, "{}"));
    }

    TEST_CASE("inspector_scripts - unfinished Speed never moves to a neighbour on the other object") {
        rig view = {};
        view.load({mover(), mover("Game.Runner")});
        const auto [a, b] = view.create_pair({
          {"Game.Mover", R"({"Speed":1})"}, {"Game.Runner", R"({"Speed":9})"},
        });
        view.play({a, b});
        REQUIRE(view.titles() == names{"Mover", "Runner"});
        editor_ui_test::activate_text_field(view.number("Speed").id);
        view.refresh();
        kit_test::type_text("17");
        view.draw();
        CHECK(view.own(b).root()["Speed"].as_i64() == 1);
        view.runtime().remove_script(view.editor.scene().find_guid(uuid_of(a)), view.entry_of(a, 0));
        SUBCASE("before the next comparison") {}
        SUBCASE("after another comparison") {
            view.editor.pump(static_cast<u32>(inspector_panel::OVERRIDE_RECOUNT_FRAMES));
            view.refresh();
        }
        view.key(ImGuiKey_Enter);
        CHECK(view.own(a).root()["Speed"].as_i64() == 9);
        CHECK(view.own(b).root()["Speed"].as_i64() == 1);
        CHECK(view.own(b, 1).root()["Speed"].as_i64() == 9);
        (void) view.editor.ok("play.stop");
    }

    TEST_CASE("inspector_scripts - unfinished Speed stays off the other script at every comparison phase") {
        constexpr auto PERIOD = static_cast<u32>(inspector_panel::OVERRIDE_RECOUNT_FRAMES);
        const auto check = [](u32 phase, bool spare) {
            CAPTURE(phase);
            CAPTURE(spare);
            rig view = {};
            view.load({mover(), mover("Game.Runner"), mover("Game.Spare")});
            const auto [a, b] = view.create_pair({
              {"Game.Mover", R"({"Speed":1})"}, {"Game.Runner", R"({"Speed":9})"},
            });
            if (spare) {
                view.attach(a, {"Game.Spare", R"({"Speed":13})"});
            }
            view.play({a, b});
            REQUIRE(view.titles() == names{"Mover", "Runner"});
            view.editor.pump(phase);
            const auto speed = view.number("Speed").id;
            editor_ui_test::activate_text_field(speed);
            view.refresh();
            kit_test::type_text("17");
            view.draw();
            REQUIRE(view.own(b).root()["Speed"].as_i64() == 1);
            view.runtime().remove_script(view.editor.scene().find_guid(uuid_of(a)), view.entry_of(a, 0));
            view.editor.pump(1);
            view.key(ImGuiKey_Enter);
            CHECK(view.own(a).root()["Speed"].as_i64() == 9);
            CHECK(view.own(b).root()["Speed"].as_i64() == 1);
            CHECK(view.own(b, 1).root()["Speed"].as_i64() == 9);
            if (spare) {
                CHECK(view.own(a, 1).root()["Speed"].as_i64() == 13);
                CHECK(view.number("Speed").id != speed);
            }
            (void) view.editor.ok("play.stop");
        };
        for (u32 phase = 0; phase < PERIOD; ++phase) {
            check(phase, false);
        }
        // Keep a spare editable Speed on A when the first script goes away.
        check(PERIOD - 1, true);
    }

    TEST_CASE("inspector_scripts - a script the game removed takes no edit and its neighbour gets none") {
        rig view = {};
        view.load({mover(), lamp()});
        const auto a = view.make("A", {{"Game.Lamp"}, {"Game.Mover", R"({"Speed":1})"}});
        const auto b = view.make("B", {{"Game.Mover", R"({"Speed":1})"}});
        view.play({a, b});
        REQUIRE(view.titles() == names{"Mover"});
        // The Lamp now stands where the Mover's place is looked for, with a field of the same name.
        view.runtime().remove_script(view.editor.scene().find_guid(uuid_of(a)), view.entry_of(a, 1));
        REQUIRE(view.classes(a) == names{"Game.Lamp"});
        view.set("Speed", "9");
        CHECK(view.refused());
        CHECK(view.own(a).root()["Speed"].as_i64() == 3);
        CHECK(view.own(b).root()["Speed"].as_i64() == 1);
        view.editor.pump(static_cast<u32>(inspector_panel::OVERRIDE_RECOUNT_FRAMES));
        view.refresh();
        CHECK(view.titles().empty());
        CHECK(view.hidden() == names{"Lamp", "Mover"});
        (void) view.editor.ok("play.stop");
        CHECK(view.classes(a) == names{"Game.Lamp", "Game.Mover"});
        CHECK(view.holds(a, 1, R"({"Speed":1})"));
    }

    TEST_CASE("inspector_scripts - a script that runs on some objects alone is still shared and says so") {
        rig view = {};
        const auto a = view.make("A", {});
        const auto b = view.make("B", {{"Game.Mover", R"({"Speed":8})"}});
        // The class loads after the start, so only the script attached afterwards gets an instance.
        (void) view.editor.ok("play.start");
        view.editor.pump(2);
        view.load({mover()});
        view.attach(a, {"Game.Mover"});
        view.editor.pump(2);
        view.select({b, a});
        REQUIRE(view.runs(a, 0));
        REQUIRE_FALSE(view.runs(b, 0));
        CHECK(view.titles() == names{"Mover"});
        CHECK(view.shows("Not running."));
        CHECK(view.shows("Only its own values are listed."));
        // B holds no Turn, and without an instance nothing gives it one.
        const auto turn = view.number("Turn");
        CHECK(turn.has(kit::item_state_flags::DISABLED));
        view.enter(turn.id, "4");
        CHECK(view.own(a).root()["Turn"].as_i64() == 2);
        CHECK_FALSE(view.own(b).root().contains("Turn"));
        // A Reset during Play writes the code's value: B's row would go if its value were taken away.
        view.choose(view.row("Speed"), RESET_VALUE_ITEM);
        CHECK(view.own(a).root()["Speed"].as_i64() == 5);
        CHECK(view.own(b).root()["Speed"].as_i64() == 5);
        (void) view.editor.ok("play.stop");
    }

    TEST_CASE("inspector_scripts - a new build is compared at once, and a held slider goes on only in its own field") {
        const auto speeding = [](value_kind type, std::string_view code) {
            return declare("Game.Mover", {{"Speed", type, code, R"({"min":0,"max":10})"}, {"Turn"}});
        };
        rig view = {};
        view.load({speeding(value_kind::INT32, "2")});
        SUBCASE("a new default") {
            const auto a = view.make("A", {{"Game.Mover"}});
            const auto b = view.make("B", {{"Game.Mover", R"({"Speed":2})"}});
            view.select({a, b});
            REQUIRE_FALSE(view.dashed(view.number("Speed")));
            view.load({speeding(value_kind::INT32, "6")});
            view.refresh();
            CHECK(view.dashed(view.number("Speed")));
        }
        SUBCASE("a slider in hand") {
            constexpr std::string_view FIRST = R"({"Speed":1})";
            constexpr std::string_view LAST = R"({"Speed":3})";
            const auto a = view.make("A", {{"Game.Mover", FIRST}});
            const auto b = view.make("B", {{"Game.Mover", LAST}});
            view.select({a, b});
            const usize steps = view.steps();
            const auto bounds = view.number("Speed").bounds;
            const math::vec2 at(bounds.min.x + 60.0f + (bounds.width() - 70.0f) * 0.7f, bounds.centre().y);
            view.mouse(at, false);
            view.mouse(at, true);
            view.draw();
            // It shows the new number and writes it on release.
            REQUIRE_FALSE(view.dashed(view.number("Speed")));
            REQUIRE(view.text(view.number("Speed")) != "3");
            CHECK(view.holds(a, 0, FIRST));
            bool written = false;
            SUBCASE("of a field that stays") {
                view.load({speeding(value_kind::INT32, "6")});
                written = true;
            }
            SUBCASE("of a field that has another type now") {
                view.load({speeding(value_kind::DOUBLE, "6")});
                // Not even one frame of the new field shows the number in hand.
                view.draw();
                CHECK(view.dashed(view.number("Speed")));
            }
            SUBCASE("of a field that is gone") {
                view.load({declare("Game.Mover", {{"Turn"}})});
            }
            view.draw();
            view.mouse(at, true);
            view.mouse(at, false);
            view.draw();
            if (written) {
                const auto speed = view.own(a).root()["Speed"].as_i64();
                CHECK(speed > 3);
                CHECK(view.own(b).root()["Speed"].as_i64() == speed);
                CHECK(view.steps() == steps + 1);
            } else {
                CHECK(view.holds(a, 0, FIRST));
                CHECK(view.holds(b, 0, LAST));
                CHECK(view.steps() == steps);
            }
        }
    }

    TEST_CASE("inspector_scripts - pins on the items of a list follow it on every object") {
        rig view = {};
        view.load({squad(), door()});
        const auto a = view.make("A", {{"Game.Door"}, {"Game.Squad"}});
        const auto b = view.make("B", {{"Game.Squad"}});
        view.play({a, b});
        auto &play = view.editor.context().play();
        const auto pin = [&](const std::string &object, std::string_view place) {
            persist_request request = {};
            request.entity = view.editor.scene().find_guid(uuid_of(object));
            request.path = std::format("{}.{}", SCRIPT_SECTION, place);
            CONJURE_REQUIRE_OK(play.pin(request));
        };
        pin(a, "scripts[1].fields.Items[2]");
        pin(b, "scripts[0].fields.Items[1]");
        view.press(view.keyed("remove_item", view.row("Items/0").bounds).id);
        names pinned = {};
        for (const auto &item : play.persisted().entries()) {
            pinned.push_back(std::format("{} {}", item.entity == uuid_of(a) ? "A" : "B", item.pointer));
        }
        std::ranges::sort(pinned);
        CHECK(pinned == names{"A /scripts/1/fields/Items", "B /scripts/0/fields/Items"});
        (void) view.editor.ok("play.stop");
        CHECK(view.holds(a, 1, R"({"Items":[5,8]})"));
        CHECK(view.holds(b, 0, R"({"Items":[5,8]})"));
    }

    TEST_CASE("inspector_scripts - a mixed list reset keeps a removed pin on the longer list") {
        rig view = {};
        view.load({squad()});
        const auto a = view.make("A", {{"Game.Squad", R"({"Items":[1,2,3,4]})"}});
        const auto b = view.make("B", {{"Game.Squad", R"({"Items":[8,9]})"}});
        view.play({a, b});
        auto &play = view.editor.context().play();
        persist_request request = {};
        request.entity = view.editor.scene().find_guid(uuid_of(a));
        request.path = std::format("{}.scripts[0].fields.Items[3]", SCRIPT_SECTION);
        CONJURE_REQUIRE_OK(play.pin(request));
        view.choose(view.row("Items"), RESET_VALUE_ITEM);
        const auto &entries = play.persisted().entries();
        REQUIRE(entries.size() == 1);
        CHECK(entries[0].entity == uuid_of(a));
        CHECK(entries[0].pointer == "/scripts/0/fields/Items");
        (void) view.editor.ok("play.stop");
        CHECK(view.holds(a, 0, R"({"Items":[2,5,8]})"));
        CHECK(view.holds(b, 0, R"({"Items":[8,9]})"));
    }

    TEST_CASE("inspector_scripts - shared list removal publishes one complete pin change") {
        rig view = {};
        view.load({squad()});
        const auto [a, b] = view.create_pair({{"Game.Squad"}});
        view.play({a, b});
        auto &play = view.editor.context().play();
        for (const auto &object : {a, b}) {
            persist_request request = {};
            request.entity = view.editor.scene().find_guid(uuid_of(object));
            request.path = std::format("{}.scripts[0].fields.Items[1]", SCRIPT_SECTION);
            CONJURE_REQUIRE_OK(play.pin(request));
        }
        const auto before = play.pins_added();
        view.editor.clear_events();
        view.press(view.keyed("remove_item", view.row("Items/0").bounds).id);
        CHECK(play.pins_added() == before + 2);
        usize notifications = 0;
        for (const auto &event : view.editor.events()) {
            if (event.name == "persist.changed") {
                ++notifications;
                const auto entries = event.data.root()["entries"];
                REQUIRE(entries.size() == 2);
                CHECK(entries[0]["entity"].as_string() != entries[1]["entity"].as_string());
                for (const auto entry : entries) {
                    CHECK(entry["path"].as_string().ends_with(".fields.Items"));
                }
            }
        }
        CHECK(notifications == 1);
        view.editor.clear_events();
        view.press(view.keyed("remove_item", view.row("Items/0").bounds).id);
        CHECK_FALSE(view.editor.saw_event("persist.changed"));
        (void) view.editor.ok("play.stop");
    }

    TEST_CASE("inspector_scripts - copying and pins ask for one object") {
        rig view = {};
        view.load({mover()});
        const auto a = view.make("A", {{"Game.Mover"}});
        const auto b = view.make("B", {{"Game.Mover", R"({"Speed":8})"}});
        const auto dimmed = [&](std::string_view item) {
            CAPTURE(item);
            const auto shown = view.entry(item);
            CHECK(shown.has(kit::item_state_flags::DISABLED));
            view.rest(shown.bounds.centre());
            CHECK(view.shows(SINGLE_OBJECT_HINT));
        };
        SUBCASE("copying") {
            view.select({a, b});
            SUBCASE("the script") {
                view.open_menu(view.sections().front());
                dimmed(inspector_panel::COPY_JSON_ITEM);
                CHECK_FALSE(view.entry(inspector_panel::REMOVE_ITEM).has(kit::item_state_flags::DISABLED));
            }
            SUBCASE("a value") {
                view.open_menu(view.row("Speed"));
                dimmed(COPY_VALUE_ITEM);
                CHECK_FALSE(view.entry(RESET_VALUE_ITEM).has(kit::item_state_flags::DISABLED));
            }
        }
        SUBCASE("pins") {
            view.play({a, b});
            SUBCASE("in the menu of a value") {
                view.open_menu(view.row("Speed"));
                dimmed(PIN_VALUE_ITEM);
            }
            SUBCASE("where the pointer is") {
                kit::record_item shown = {};
                SUBCASE("on the header") {
                    shown = view.sections().front();
                }
                SUBCASE("on a row") {
                    shown = view.row("Speed");
                }
                const auto label = shown.bounds.min + math::vec2(85.0f, 11.0f);
                view.mouse(label, false);
                view.mouse(label, false);
                const auto pin = view.within(kind::PIN_TOGGLE, shown.bounds);
                CHECK(pin.has(kit::item_state_flags::DISABLED));
                CHECK(view.text(pin) == SINGLE_OBJECT_HINT);
                view.mouse(pin.bounds.centre(), false);
                view.mouse(pin.bounds.centre(), true);
                view.mouse(pin.bounds.centre(), false);
                editor_ui_test::alt_click(label, [&] { view.draw(); });
            }
            CHECK(view.editor.context().play().persisted().empty());
        }
    }

    TEST_CASE("inspector_scripts - an edit of a prefab's instance stays in the scene as an override") {
        rig view = {};
        view.load({mover()});
        const auto a = view.make("A", {{"Game.Mover", R"({"Speed":1})"}});
        const auto b = view.make("B", {{"Game.Mover"}});
        (void) view.editor.ok("prefab.create", core::json::object({{"entity", a}, {"path", "prefabs/first"}}));
        const auto path = view.editor.project_directory() / "assets" / "prefabs" / "first.prefab.json";
        const std::string file = editor_test::read_text_file(path);
        REQUIRE_FALSE(file.empty());
        view.select({a, b});
        view.set("Speed", "8");
        CHECK(view.holds(a, 0, R"({"Speed":8})"));
        CHECK(view.holds(b, 0, R"({"Speed":8})"));
        CHECK(editor_test::read_text_file(path) == file);
        view.select({a});
        CHECK(view.shows("1 override"));
    }

    TEST_CASE("inspector_scripts - one object is edited by component.set as before, several by one set of all") {
        rig view = {};
        view.load({mover()});
        const auto a = view.make("A", {{"Game.Mover"}});
        const auto b = view.make("B", {{"Game.Mover"}});
        const auto command = [&] {
            const auto entries = view.editor.context().undo().entries();
            REQUIRE_FALSE(entries.empty());
            REQUIRE(entries.back()->redo.size() == 1);
            return entries.back()->redo.front().name;
        };
        const usize steps = view.steps();
        view.select({a});
        view.set("Speed", "8");
        CHECK(command() == "component.set");
        CHECK(view.holds(a, 0, R"({"Speed":8})"));
        CHECK(view.holds(b, 0, "{}"));
        CHECK(view.steps() == steps + 1);
        view.select({a, b});
        view.set("Speed", "9");
        CHECK(command() == "component.set_many");
        CHECK(view.holds(a, 0, R"({"Speed":9})"));
        CHECK(view.holds(b, 0, R"({"Speed":9})"));
        CHECK(view.steps() == steps + 2);
    }

    TEST_CASE("inspector_scripts - an edit too large for the history is taken back on every object") {
        rig view = {};
        view.load({mover()});
        const auto a = view.make("A", {{"Game.Mover"}});
        const auto b = view.make("B", {{"Game.Mover"}});
        view.select({a, b});
        view.set("Speed", "8");
        auto &history = view.editor.context().undo();
        REQUIRE_FALSE(history.entries().empty());
        const u64 size = undo_stack::size_of(*history.entries().back()).total();
        view.undo();
        history.set_size_limit(size - 1);
        const usize steps = view.steps();
        view.set("Speed", "8");
        CHECK(view.holds(a, 0, "{}"));
        CHECK(view.holds(b, 0, "{}"));
        CHECK(view.steps() == steps);
        CHECK(view.editor.log().contains(core::log_level::WARN, "The change exceeds the Undo budget."));
    }

    TEST_CASE("inspector_scripts - a held value ends with the selection it began on") {
        rig view = {};
        view.load({mover()});
        const auto a = view.make("A", {{"Game.Mover"}});
        const auto b = view.make("B", {{"Game.Mover"}});
        const auto c = view.make("C", {{"Game.Mover"}});
        auto &context = view.editor.context();
        inspector_selection selection = {};
        u64 generation = 0;
        const script_key script = {.hash = scripting::script_name_hash("Game.Mover")};
        const auto values = [&]() -> inspector_values & {
            REQUIRE(selection.prepare(context, generation));
            return CONJURE_REQUIRE_NOT_NULL(
              selection.read_script(context, script, std::string_view("/scripts/0/fields").size())
            );
        };
        context.selection().set(std::array{uuid_of(a), uuid_of(b)});
        const std::string path = std::format("{}.scripts[0].fields.Speed", SCRIPT_SECTION);
        values().draft.path = path;
        const u64 started = generation;
        CHECK(values().draft.path == path);
        CHECK(generation == started);
        context.selection().set(std::array{uuid_of(c), uuid_of(b)});
        CHECK(values().draft.path.empty());
        CHECK(generation != started);
    }

    TEST_CASE("inspector_scripts - the values of a thousand objects are read again only when a script changed") {
        rig view = {};
        view.load({mover()});
        const auto objects = many_movers(view, 1000);
        auto &context = view.editor.context();
        context.selection().set(objects);
        inspector_selection selection = {};
        const auto kept = [&] { return kept_samples(context, selection, objects.size()); };
        CHECK_FALSE(kept());
        CHECK(kept());
        view.editor.pump(3);
        CHECK(kept());
        // A drag of the gizmo makes a new revision of the scene in every frame, and changes no script.
        const auto last = objects.back().to_string();
        (void) view.editor.ok("entity.set_transform", core::json::object({
          {"entity", last}, {"position", core::json::array({1, 2, 3})},
        }));
        CHECK(kept());
        (void) view.editor.ok("component.set", core::json::object({
          {"entity", last}, {"path", "script.scripts[0].fields.Speed"}, {"value", 4},
        }));
        CHECK_FALSE(kept());
        CHECK(kept());
    }

    TEST_CASE("inspector_scripts - Play compares a large selection less often and a paused step at once") {
        usize count = 0;
        u64 frames = 0;
        SUBCASE("two objects") {
            count = 2;
            frames = 15;
        }
        SUBCASE("250 objects") {
            count = 250;
            frames = 30;
        }
        SUBCASE("a thousand objects") {
            count = 1000;
            frames = 75;
        }
        rig view = {};
        view.load({mover()});
        const auto objects = many_movers(view, count);
        auto &context = view.editor.context();
        inspector_selection selection = {};
        const auto kept = [&] { return kept_samples(context, selection, count); };
        (void) view.editor.ok("play.start");
        context.selection().set(objects);
        view.editor.pump(2);
        CHECK_FALSE(kept());
        const u64 start = context.play().simulation_frame();
        for (u64 offset = 1; offset <= frames; ++offset) {
            CAPTURE(offset);
            view.editor.pump(1);
            REQUIRE(context.play().simulation_frame() == start + offset);
            CHECK(kept() == (offset < frames));
        }
        // Nothing would compare the last step of a paused game later.
        (void) view.editor.ok("play.pause");
        (void) kept();
        view.editor.pump(16);
        CHECK(kept());
        for (int step = 0; step < 2; ++step) {
            (void) view.editor.ok("play.step", core::json::object({{"fixedSteps", 1}}));
            CHECK_FALSE(kept());
            CHECK(kept());
        }
        (void) view.editor.ok("play.stop");
    }

    TEST_CASE("inspector_scripts - lists that differ show one dash that takes no edit but Reset and Paste") {
        rig view = {};
        view.load({squad()});
        constexpr std::string_view FIRST = R"({"Items":[7]})";
        const auto a = view.make("A", {{"Game.Squad", FIRST}});
        const auto b = view.make("B", {{"Game.Squad"}});
        view.select({a, b});
        REQUIRE(view.rows() == names{"Items", "Name"});
        const auto list = view.control(kind::TEXT_FIELD, "Items");
        const auto name = view.control(kind::TEXT_FIELD, "Name");
        CHECK(view.dashed(list));
        const usize steps = view.steps();
        SUBCASE("the pointer") {
            view.mouse(list.bounds.centre(), false);
            view.mouse(list.bounds.centre(), false);
            CHECK(ImGui::GetMouseCursor() == ImGuiMouseCursor_Arrow);
            view.mouse(name.bounds.centre(), false);
            view.mouse(name.bounds.centre(), false);
            CHECK(ImGui::GetMouseCursor() == ImGuiMouseCursor_TextInput);
        }
        SUBCASE("typing") {
            const auto &edits = view.ui.kit().edits();
            editor_ui_test::activate_text_field(list.id);
            view.refresh();
            CHECK_FALSE(edits.owns(list.id));
            view.enter(list.id, "[1]");
            CHECK(view.holds(a, 0, FIRST));
            CHECK(view.holds(b, 0, "{}"));
            CHECK(view.steps() == steps);
            editor_ui_test::activate_text_field(name.id);
            view.refresh();
            CHECK(edits.owns(name.id));
            view.key(ImGuiKey_Escape);
        }
        SUBCASE("Reset") {
            view.choose(view.row("Items"), RESET_VALUE_ITEM);
            CHECK(view.holds(a, 0, "{}"));
            CHECK(view.holds(b, 0, "{}"));
            CHECK(view.steps() == steps + 1);
            view.undo();
            CHECK(view.holds(a, 0, FIRST));
        }
        SUBCASE("Paste") {
            editor_ui_test::use_panel_clipboard("[7,8]");
            view.choose(view.row("Items"), PASTE_VALUE_ITEM);
            CHECK(view.holds(a, 0, R"({"Items":[7,8]})"));
            CHECK(view.holds(b, 0, R"({"Items":[7,8]})"));
            CHECK(view.steps() == steps + 1);
            view.refresh();
            CHECK(view.rows() == names{"Items/0", "Items/1", "Name"});
        }
    }

    TEST_CASE("inspector_scripts - an infinite part of a vector is not edited, an infinite single number is") {
        rig view = {};
        view.load({declare("Game.Kit", {
          {"Offset", value_kind::VEC3, "[0,0,0]"}, {"Weight", value_kind::FLOAT},
        })});
        constexpr std::string_view BEFORE = R"({"Offset":[1,"inf",3],"Weight":"inf"})";
        const auto a = view.make("A", {{"Game.Kit", BEFORE}});
        const auto b = view.make("B", {{"Game.Kit", BEFORE}});
        view.select({a, b});
        const auto check = [&](std::string_view fields) {
            CHECK(view.holds(a, 0, fields));
            CHECK(view.holds(b, 0, fields));
        };
        const usize steps = view.steps();
        // A text in its place would leave each object a vector its script cannot read.
        view.enter(view.control(kind::TEXT_FIELD, "Offset/1").id, "5");
        CHECK(view.refused());
        check(BEFORE);
        CHECK(view.steps() == steps);
        view.refresh();
        view.set("Offset/0", "4");
        check(R"({"Offset":[4,"inf",3],"Weight":"inf"})");
        view.set("Weight", "2.5");
        check(R"({"Offset":[4,"inf",3],"Weight":2.5})");
        CHECK(view.own(a).root()["Weight"].is_number());
        CHECK(view.steps() == steps + 2);
    }

    TEST_CASE("inspector_scripts - a value the class lost has a row only while every object holds it") {
        rig view = {};
        constexpr std::string_view FIRST = R"({"Speed":1,"Old":3})";
        constexpr std::string_view LAST = R"({"Speed":2,"Old":4,"Rare":1})";
        const auto a = view.make("A", {{"Game.Mover", FIRST}});
        const auto b = view.make("B", {{"Game.Mover", LAST}});
        view.load({declare("Game.Mover", {{"Speed", value_kind::INT32, "5"}})});
        view.select({a, b});
        CHECK(view.titles() == names{"Mover"});
        CHECK(view.rows() == names{"Speed", "Old"});
        const usize steps = view.steps();
        const auto old = view.number("Old");
        CHECK(view.dashed(old));
        view.enter(old.id, "9");
        CHECK(view.holds(a, 0, FIRST));
        CHECK(view.holds(b, 0, LAST));
        CHECK(view.steps() == steps);
        view.set("Speed", "6");
        CHECK(view.holds(a, 0, R"({"Speed":6,"Old":3})"));
        CHECK(view.holds(b, 0, R"({"Speed":6,"Old":4,"Rare":1})"));
    }
}

#endif
