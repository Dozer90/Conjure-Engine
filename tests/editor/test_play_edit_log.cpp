#include "conjure/testing/doctest.h"

#include "editor_test_support.h"

#include "conjure/core/json/document.h"
#include "conjure/core/uuid.h"
#include "conjure/editor/command_dispatcher.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/persist_list.h"
#include "conjure/editor/play_controller.h"
#include "conjure/editor/play_edit_log.h"
#include "conjure/scene/scene.h"

#include <array>
#include <format>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// play_edit_log.h: who changed what during play (04b 3.16.3, the Persist table's "Changed by"): the dispatcher logs
// every scene edit a command makes while playing with the command's origin, and a value that changed without a
// command is the game's.

using namespace conjure;
using namespace conjure::editor;

namespace {
    /// <summary>
    /// A command of the UI (client 0), as the panels send it through the dispatcher.
    /// </summary>
    void ui_command(editor_test::headless_editor &editor, std::string_view name, core::json::document args) {
        command_request request = {};
        request.name = std::string(name);
        request.args = std::move(args);
        request.clientId = 0;
        const core::result<core::json::document> ran = editor.context().dispatcher().execute(request);
        REQUIRE_MESSAGE(ran.has_value(), name);
    }

    /// <summary>
    /// Pins a value, a component or an entity through play.persist and returns the pin the list holds for it.
    /// </summary>
    [[nodiscard]] persist_entry pin(editor_test::headless_editor &editor, core::json::document args) {
        const core::json::document pinned = editor.ok("play.persist", std::move(args));
        const core::json::value entry = pinned.root()["entry"];
        for (const persist_entry &held : editor.context().play().persisted().entries()) {
            const bool sameScope = to_string(held.scope) == entry["scope"].as_string();
            if (held.entity.to_string() == entry["entity"].as_string() && sameScope &&
              held.path == entry["path"].as_string("") && held.component == entry["component"].as_string("")) {
                return held;
            }
        }
        FAIL("the pin is not in the list");
        return {};
    }

    [[nodiscard]] edit_origin changed_by(editor_test::headless_editor &editor, const persist_entry &entry) {
        return editor.context().play().changed_by(entry);
    }

    /// <summary>
    /// Moves an entity without a command: what the running game (a script, a system) does.
    /// </summary>
    void move_by_game(editor_test::headless_editor &editor, const std::string &guid, f32 x) {
        scene::scene &scene = editor.scene();
        const ecs::entity entity = scene.find_guid(core::uuid::parse(guid).value());
        math::transform transform = scene.local_transform_of(entity).value();
        transform.position.x = x;
        CONJURE_REQUIRE_OK(scene.set_local_transform(entity, transform));
    }

    /// <summary>
    /// The places the play controller's log holds for an entity's local transform, as their pointers in log order.
    /// </summary>
    [[nodiscard]] std::vector<std::string> transform_places(editor_test::headless_editor &editor) {
        std::vector<std::string> pointers = {};
        for (const play_edit &edit : editor.context().play().edits().edits()) {
            if (edit.component == "conjure.scene.local_transform") {
                pointers.push_back(edit.pointer);
            }
        }
        return pointers;
    }

    [[nodiscard]] core::json::document set_position(const std::string &guid, f32 x) {
        return core::json::object({
          {"entity", guid},
          {"path", "transform.position"},
          {"value", core::json::array({x, 0.0f, 0.0f})},
        });
    }
}

TEST_SUITE("editor/play_edit_log") {

    TEST_CASE("play_edit_log - every origin has its wire name") {
        CHECK(to_string(edit_origin::NONE) == "none");
        CHECK(to_string(edit_origin::EDITOR) == "editor");
        CHECK(to_string(edit_origin::INSPECTOR) == "inspector");
        CHECK(to_string(edit_origin::GIZMO) == "gizmo");
        CHECK(to_string(edit_origin::CLIENT) == "client");
        CHECK(to_string(edit_origin::GAME) == "game");
        CHECK(to_string(static_cast<edit_origin>(200)).empty());
        const play_edit_log log = {};
        CHECK(log.edits().empty());
    }

    TEST_CASE("same_json_value - numbers by value, objects in any member order, arrays element by element") {
        const auto parse = [](std::string_view text) {
            return core::json::document::parse(text).value();
        };
        CHECK(same_json_value(parse("2").root(), parse("2.0").root()));
        CHECK_FALSE(same_json_value(parse("2").root(), parse("2.5").root()));
        CHECK(same_json_value(parse(R"({"a":1,"b":[1,2]})").root(), parse(R"({"b":[1.0,2],"a":1})").root()));
        CHECK_FALSE(same_json_value(parse(R"({"a":1})").root(), parse(R"({"a":1,"b":2})").root()));
        CHECK_FALSE(same_json_value(parse("[1,2]").root(), parse("[1,2,3]").root()));
        CHECK_FALSE(same_json_value(parse(R"("1")").root(), parse("1").root()));
        CHECK(same_json_value(parse("null").root(), parse("null").root()));
    }

    TEST_CASE("play_edit_log - a value changed by a command names the command's origin, the UI's by its scope") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Cell");
        (void) editor.ok("play.start");
        const persist_entry position =
          pin(editor, core::json::object({{"entity", guid}, {"path", "transform.position"}}));
        // Nothing changed it yet.
        CHECK(changed_by(editor, position) == edit_origin::NONE);

        // The UI's commands are the editor's unless a panel's scope says otherwise.
        ui_command(editor, "component.set", set_position(guid, 1.0f));
        CHECK(changed_by(editor, position) == edit_origin::EDITOR);
        {
            const edit_origin_scope scope(editor.context().play(), edit_origin::INSPECTOR);
            ui_command(editor, "component.set", set_position(guid, 2.0f));
        }
        CHECK(changed_by(editor, position) == edit_origin::INSPECTOR);
        CHECK(editor.context().play().ui_origin() == edit_origin::EDITOR);
        {
            const edit_origin_scope scope(editor.context().play(), edit_origin::GIZMO);
            ui_command(editor, "component.set_many", core::json::object({
              {"sets", core::json::array({set_position(guid, 3.0f)})},
            }));
        }
        CHECK(changed_by(editor, position) == edit_origin::GIZMO);
        // A protocol client's command is a client's, whatever scope the UI is in.
        {
            const edit_origin_scope scope(editor.context().play(), edit_origin::INSPECTOR);
            (void) editor.ok("component.set", set_position(guid, 4.0f));
        }
        CHECK(changed_by(editor, position) == edit_origin::CLIENT);
        // Agents read it too: play.persisted's changedBy.
        const core::json::document listed = editor.ok("play.persisted");
        REQUIRE(listed.root()["entries"].size() == 1);
        CHECK(listed.root()["entries"][0]["changedBy"].as_string() == "client");
        (void) editor.ok("play.stop");
    }

    TEST_CASE("play_edit_log - a value the game changed without a command is the game's, after a command too") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Cell");
        (void) editor.ok("play.start");
        const persist_entry position =
          pin(editor, core::json::object({{"entity", guid}, {"path", "transform.position"}}));
        const persist_entry transform =
          pin(editor, core::json::object({{"entity", guid}, {"path", "transform.scale"}}));
        // No command: different from the snapshot is the game's.
        move_by_game(editor, guid, 5.0f);
        CHECK(changed_by(editor, position) == edit_origin::GAME);
        // Moved back by the game to where it was: nothing changed it.
        move_by_game(editor, guid, 0.0f);
        CHECK(changed_by(editor, position) == edit_origin::NONE);
        // A command, then the game: the value is no longer what the command left.
        (void) editor.ok("component.set", set_position(guid, 1.0f));
        CHECK(changed_by(editor, position) == edit_origin::CLIENT);
        move_by_game(editor, guid, 7.0f);
        CHECK(changed_by(editor, position) == edit_origin::GAME);
        // An edit of another value of the component reaches neither the position pin's value nor the scale.
        CHECK(changed_by(editor, transform) == edit_origin::NONE);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("play_edit_log - component and entity pins take the latest edit inside them, and the game's change") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Cell");
        const std::string other = editor.create_entity("Other");
        (void) editor.ok("play.start");
        const persist_entry component =
          pin(editor, core::json::object({{"entity", guid}, {"component", "transform"}}));
        const persist_entry entity = pin(editor, core::json::object({{"entity", other}}));
        CHECK(changed_by(editor, component) == edit_origin::NONE);
        CHECK(changed_by(editor, entity) == edit_origin::NONE);

        // A value inside the component; the whole component pin names its command.
        {
            const edit_origin_scope scope(editor.context().play(), edit_origin::INSPECTOR);
            ui_command(editor, "component.set", set_position(guid, 2.0f));
        }
        CHECK(changed_by(editor, component) == edit_origin::INSPECTOR);
        // The entity pin: a rename is the entity's name component.
        ui_command(editor, "entity.rename", core::json::object({{"entity", other}, {"name", "Renamed"}}));
        CHECK(changed_by(editor, entity) == edit_origin::EDITOR);
        // The game moving the entity afterwards is the game's, for the whole entity too.
        move_by_game(editor, other, 9.0f);
        CHECK(changed_by(editor, entity) == edit_origin::GAME);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("play_edit_log - a component switched off by a command leaves the entity's other places alone") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Cell");
        (void) editor.ok("component.add", core::json::object({{"entity", guid}, {"type", "sprite"}}));
        (void) editor.ok("play.start");
        const persist_entry position =
          pin(editor, core::json::object({{"entity", guid}, {"path", "transform.position"}}));
        const persist_entry sprite = pin(editor, core::json::object({{"entity", guid}, {"component", "sprite"}}));
        {
            const edit_origin_scope scope(editor.context().play(), edit_origin::INSPECTOR);
            ui_command(editor, "component.set", set_position(guid, 1.0f));
        }
        (void) editor.ok("component.set_enabled", core::json::object({
          {"entity", guid}, {"type", "sprite"}, {"enabled", false},
        }));
        CHECK(changed_by(editor, sprite) == edit_origin::CLIENT);
        CHECK(changed_by(editor, position) == edit_origin::INSPECTOR);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("play_edit_log - a batch's edits are logged once it succeeds, a rolled-back one changes nothing") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Cell");
        (void) editor.ok("play.start");
        const persist_entry position =
          pin(editor, core::json::object({{"entity", guid}, {"path", "transform.position"}}));
        // An atomic batch whose second step fails is rolled back: the first step's edit is not logged.
        const core::json::document failing = core::json::object({
          {"atomic", true},
          {"commands", core::json::array({
            core::json::object({{"cmd", "component.set"}, {"args", set_position(guid, 1.0f)}}),
            core::json::object({{"cmd", "entity.rename"}, {"args", core::json::object({
              {"entity", "00000000-0000-0000-0000-000000000001"},
              {"name", "Gone"},
            })}}),
          })},
        });
        CHECK(editor.fail("editor.batch", failing) == protocol_error_code::ENTITY_NOT_FOUND);
        CHECK(changed_by(editor, position) == edit_origin::NONE);
        CHECK(editor.context().play().edits().edits().empty());
        const core::json::document passing = core::json::object({
          {"commands", core::json::array({
            core::json::object({{"cmd", "component.set"}, {"args", set_position(guid, 1.0f)}}),
          })},
        });
        (void) editor.ok("editor.batch", passing);
        CHECK(changed_by(editor, position) == edit_origin::CLIENT);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("play_edit_log - an entity destroyed by a command names it, one the game destroyed is the game's") {
        editor_test::headless_editor editor = {};
        const std::string byCommand = editor.create_entity("ByCommand");
        const std::string byGame = editor.create_entity("ByGame");
        (void) editor.ok("play.start");
        const persist_entry first = pin(editor, core::json::object({{"entity", byCommand}}));
        const persist_entry second = pin(editor, core::json::object({{"entity", byGame}}));
        ui_command(editor, "entity.destroy", core::json::object({{"entity", byCommand}}));
        scene::scene &scene = editor.scene();
        CONJURE_REQUIRE_OK(scene.destroy_now(scene.find_guid(core::uuid::parse(byGame).value())));
        CHECK(changed_by(editor, first) == edit_origin::EDITOR);
        CHECK(changed_by(editor, second) == edit_origin::GAME);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("regression - phase4a data-1 an entity a command made in play is the game's once the game moves it") {
        editor_test::headless_editor editor = {};
        const std::string original = editor.create_entity("Enemy");
        (void) editor.ok("play.start");
        // Ctrl+D in play: the copy's inverse destroys it, an edit of it as a whole.
        core::json::document duplicated = core::json::document::object();
        {
            command_request request = {};
            request.name = "entity.duplicate";
            request.args = core::json::object({{"entity", original}});
            request.clientId = 0;
            core::result<core::json::document> ran = editor.context().dispatcher().execute(request);
            REQUIRE(ran.has_value());
            duplicated = std::move(ran).value();
        }
        REQUIRE(duplicated.root()["guids"].size() == 1);
        const std::string copy = std::string(duplicated.root()["guids"][0].as_string());
        // Pinned (the whole entity, as it was made in play): the editor made it, and it still holds what it left.
        const persist_entry pinned = pin(editor, core::json::object({{"entity", copy}}));
        CHECK(pinned.scope == persist_scope::ENTITY);
        CHECK(changed_by(editor, pinned) == edit_origin::EDITOR);
        const play_edit *made = nullptr;
        for (const play_edit &edit : editor.context().play().edits().edits()) {
            if (edit.entity.to_string() == copy && edit.component.empty()) {
                made = &edit;
            }
        }
        REQUIRE(made != nullptr);
        CHECK_FALSE(made->removed);
        REQUIRE(made->after.has_value());
        CHECK(made->after->root()["conjure.scene.local_transform"].is_object());
        // The game moves it: no longer what the command left.
        move_by_game(editor, copy, 4.0f);
        CHECK(changed_by(editor, pinned) == edit_origin::GAME);
        // And back where the command left it: the command's again.
        move_by_game(editor, copy, 0.0f);
        CHECK(changed_by(editor, pinned) == edit_origin::EDITOR);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("regression - phase4a data-1 a prefab reverted in play is the game's once the game moves its root") {
        editor_test::headless_editor editor = {};
        const std::string root = editor.create_entity("Cell");
        (void) editor.ok("prefab.create", core::json::object({{"entity", root}, {"path", "prefabs/cell"}}));
        (void) editor.ok("play.start");
        const persist_entry position =
          pin(editor, core::json::object({{"entity", root}, {"path", "transform.position"}}));
        ui_command(editor, "prefab.revert", core::json::object({{"entity", root}}));
        CHECK(changed_by(editor, position) == edit_origin::EDITOR);
        move_by_game(editor, root, 6.0f);
        CHECK(changed_by(editor, position) == edit_origin::GAME);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("regression - phase4a data-2 an entity the game destroys after a command changed it is the game's") {
        editor_test::headless_editor editor = {};
        const std::string enemy = editor.create_entity("Enemy");
        const std::string other = editor.create_entity("Other");
        (void) editor.ok("play.start");
        const persist_entry whole = pin(editor, core::json::object({{"entity", enemy}}));
        const persist_entry position =
          pin(editor, core::json::object({{"entity", other}, {"path", "transform.position"}}));
        // The Inspector types a value into each, then the game destroys both without a command.
        {
            const edit_origin_scope scope(editor.context().play(), edit_origin::INSPECTOR);
            ui_command(editor, "component.set", set_position(enemy, 2.0f));
            ui_command(editor, "component.set", set_position(other, 3.0f));
        }
        CHECK(changed_by(editor, whole) == edit_origin::INSPECTOR);
        scene::scene &scene = editor.scene();
        CONJURE_REQUIRE_OK(scene.destroy_now(scene.find_guid(core::uuid::parse(enemy).value())));
        CONJURE_REQUIRE_OK(scene.destroy_now(scene.find_guid(core::uuid::parse(other).value())));
        CHECK(changed_by(editor, whole) == edit_origin::GAME);
        CHECK(changed_by(editor, position) == edit_origin::GAME);
        const core::json::document listed = editor.ok("play.persisted");
        for (const core::json::value entry : listed.root()["entries"]) {
            CHECK(entry["changedBy"].as_string() == "game");
        }
        (void) editor.ok("play.stop");
    }

    TEST_CASE("regression - phase4a data-2 an entity a command destroyed after another edit names the destroying one") {
        editor_test::headless_editor editor = {};
        const std::string enemy = editor.create_entity("Enemy");
        (void) editor.ok("play.start");
        const persist_entry whole = pin(editor, core::json::object({{"entity", enemy}}));
        {
            const edit_origin_scope scope(editor.context().play(), edit_origin::INSPECTOR);
            ui_command(editor, "component.set", set_position(enemy, 2.0f));
        }
        // A protocol client destroys it: its edit removed the entity, the latest one.
        (void) editor.ok("entity.destroy", core::json::object({{"entity", enemy}}));
        CHECK(changed_by(editor, whole) == edit_origin::CLIENT);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("same_as_edited - any component but the scripts compares exactly: 2 and 2.0 differ, member order not") {
        editor_test::headless_editor editor = {};
        const auto parse = [](std::string_view text) {
            return core::json::document::parse(text).value();
        };
        const core::json::document integer = parse(R"({"index":2})");
        const core::json::document real = parse(R"({"index":2.0})");
        CHECK(same_as_edited(editor.context(), "conjure.scene.layer", integer.root(), integer.root()));
        CHECK_FALSE(same_as_edited(editor.context(), "conjure.scene.layer", integer.root(), real.root()));
        CHECK(same_as_edited(
          editor.context(),
          "conjure.scene.local_transform",
          parse(R"({"a":1,"b":2})").root(),
          parse(R"({"b":2,"a":1})").root()
        ));
    }

    TEST_CASE("play_edit_log - the log is cleared at play.start and play.stop, and nothing is changed while editing") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Cell");
        // While editing the undo stack records the command: no play edit is logged.
        (void) editor.ok("component.set", set_position(guid, 1.0f));
        CHECK(editor.context().play().edits().edits().empty());
        (void) editor.ok("play.start");
        (void) editor.ok("component.set", set_position(guid, 2.0f));
        REQUIRE(editor.context().play().edits().edits().size() == 1);
        const play_edit &edit = editor.context().play().edits().edits()[0];
        CHECK(edit.component == "conjure.scene.local_transform");
        CHECK(edit.pointer == "/position");
        CHECK(edit.origin == edit_origin::CLIENT);
        REQUIRE(edit.after.has_value());
        CHECK(edit.after->root()["position"][0].as_f64() == doctest::Approx(2.0));
        const persist_entry position =
          pin(editor, core::json::object({{"entity", guid}, {"path", "transform.position"}}));
        (void) editor.ok("play.stop");
        CHECK(editor.context().play().edits().edits().empty());
        CHECK(changed_by(editor, position) == edit_origin::NONE);
        (void) editor.ok("play.start");
        CHECK(editor.context().play().edits().edits().empty());
        (void) editor.ok("play.stop");
    }

    TEST_CASE("play_edit_log - F591 repairing a non-finite position records only that member") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Body");
        (void) editor.ok("play.start");
        move_by_game(editor, guid, std::numeric_limits<f32>::infinity());
        (void) editor.ok("entity.set_transform", core::json::object({
          {"entity", guid}, {"position", core::json::array({1, 2, 3})},
        }));
        CHECK(transform_places(editor) == std::vector<std::string>{"/position"});
        (void) editor.ok("play.stop");
    }

    TEST_CASE("play_edit_log - set_transform logs each changed member as its own place") {
        // editor UX round 2, item 15: a move is a /position place, so a pin of the position alone keeps it.
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Cell");
        (void) editor.ok("play.start");
        (void) editor.ok("entity.set_transform", core::json::object({
          {"entity", guid},
          {"position", core::json::array({1.0f, 2.0f, 3.0f})},
        }));
        CHECK(transform_places(editor) == std::vector<std::string>{"/position"});
        // Two members at once: one place each; the position's place is kept once, as its latest edit.
        (void) editor.ok("entity.set_transform", core::json::object({
          {"entity", guid},
          {"position", core::json::array({4.0f, 2.0f, 3.0f})},
          {"scale", core::json::array({2.0f, 2.0f, 2.0f})},
        }));
        CHECK(transform_places(editor) == std::vector<std::string>{"/position", "/scale"});
        const play_edit &scale = editor.context().play().edits().edits().back();
        REQUIRE(scale.after.has_value());
        CHECK(scale.after->root()["scale"][0].as_f64() == doctest::Approx(2.0));
        CHECK(scale.origin == edit_origin::CLIENT);
        // A turn: its member alone.
        (void) editor.ok("entity.set_transform", core::json::object({
          {"entity", guid},
          {"rotation", core::json::array({0.0f, 90.0f, 0.0f})},
        }));
        CHECK(transform_places(editor) == std::vector<std::string>{"/position", "/scale", "/rotation"});
        // Nothing changed: the whole transform, as before members were told apart.
        (void) editor.ok("entity.set_transform", core::json::object({{"entity", guid}}));
        CHECK(transform_places(editor) == std::vector<std::string>{"/position", "/scale", "/rotation", ""});
        (void) editor.ok("play.stop");

        // A world-space move of a child: the local transform is worked out through its parent's, and only the
        // member that moved is a place.
        const std::string parent = editor.create_entity("Parent");
        const std::string child = editor.create_entity("Child", parent);
        (void) editor.ok("entity.set_transform", core::json::object({
          {"entity", parent},
          {"position", core::json::array({10.0f, 0.0f, 0.0f})},
        }));
        (void) editor.ok("play.start");
        (void) editor.ok("entity.set_transform", core::json::object({
          {"entity", child},
          {"position", core::json::array({12.0f, 0.0f, 0.0f})},
          {"space", "world"},
        }));
        CHECK(transform_places(editor) == std::vector<std::string>{"/position"});
        const play_edit &moved = editor.context().play().edits().edits().back();
        CHECK(moved.entity.to_string() == child);
        REQUIRE(moved.after.has_value());
        CHECK(moved.after->root()["position"][0].as_f64() == doctest::Approx(2.0));
        (void) editor.ok("play.stop");
    }

    TEST_CASE("play_edit_log - a set_transform without a local result (editor.batch) logs the whole component") {
        // editor UX round 2, item 15: a batch's steps are noted without their results, so nothing tells which member
        // changed: the whole transform is the place, as before.
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Cell");
        (void) editor.ok("play.start");
        (void) editor.ok("editor.batch", core::json::object({
          {"commands", core::json::array({
            core::json::object({{"cmd", "entity.set_transform"}, {"args", core::json::object({
              {"entity", guid},
              {"position", core::json::array({1.0f, 0.0f, 0.0f})},
            })}}),
          })},
        }));
        CHECK(transform_places(editor) == std::vector<std::string>{""});
        // The same through the log alone: a result with no 'local', or one that is not an object.
        play_edit_log log = {};
        core::json::document inverse = core::json::object({
          {"entity", guid},
          {"position", core::json::array({0.0f, 0.0f, 0.0f})},
          {"space", "local"},
        });
        const command_inverse step = {"entity.set_transform", std::move(inverse)};
        const core::json::document none = core::json::document::object();
        log.note(editor.context(), step, none.root(), edit_origin::GIZMO);
        const core::json::document notObject = core::json::object({{"local", 3}});
        log.note(editor.context(), step, notObject.root(), edit_origin::GIZMO);
        REQUIRE(log.edits().size() == 1);
        CHECK(log.edits()[0].component == "conjure.scene.local_transform");
        CHECK(log.edits()[0].pointer.empty());
        (void) editor.ok("play.stop");
    }

    TEST_CASE("play_edit_log - places_version moves only on a new place") {
        // editor UX round 2, item 15: the hierarchy's dot is rebuilt on a new place, never on every frame of a drag.
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Cell");
        (void) editor.ok("play.start");
        const play_edit_log &log = editor.context().play().edits();
        const u64 start = log.places_version();
        (void) editor.ok("component.set", set_position(guid, 1.0f));
        CHECK(log.places_version() == start + 1);
        for (int frame = 0; frame < 4; ++frame) {
            (void) editor.ok("component.set", set_position(guid, 2.0f + static_cast<f32>(frame)));
        }
        CHECK(log.places_version() == start + 1);
        // set_transform's position is the same place as component.set's.
        (void) editor.ok("entity.set_transform", core::json::object({
          {"entity", guid},
          {"position", core::json::array({9.0f, 0.0f, 0.0f})},
        }));
        CHECK(log.places_version() == start + 1);
        (void) editor.ok("entity.rename", core::json::object({{"entity", guid}, {"name", "Renamed"}}));
        CHECK(log.places_version() == start + 2);
        (void) editor.ok("entity.rename", core::json::object({{"entity", guid}, {"name", "Again"}}));
        CHECK(log.places_version() == start + 2);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("play_edit_log - places_version never goes back: clear() keeps counting") {
        // editor UX round 2, item 15: a cache that saw a number in one session never sees it again in the next.
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Cell");
        (void) editor.ok("play.start");
        play_edit_log log = {};
        CHECK(log.places_version() == 0);
        const core::json::document none = core::json::document::object();
        const command_inverse rename = {"entity.rename", core::json::object({{"entity", guid}, {"name", "Cell"}})};
        log.note(editor.context(), rename, none.root(), edit_origin::EDITOR);
        CHECK(log.places_version() == 1);
        // A clear that forgets a place moves it once; one with nothing to forget does not.
        log.clear();
        CHECK(log.edits().empty());
        CHECK(log.places_version() == 2);
        log.clear();
        CHECK(log.places_version() == 2);
        log.note(editor.context(), rename, none.root(), edit_origin::EDITOR);
        CHECK(log.places_version() == 3);

        // The play controller's log across sessions: play.stop and play.start clear it and it still only grows.
        (void) editor.ok("component.set", set_position(guid, 1.0f));
        const u64 during = editor.context().play().edits().places_version();
        (void) editor.ok("play.stop");
        const u64 stopped = editor.context().play().edits().places_version();
        CHECK(stopped == during + 1);
        (void) editor.ok("play.start");
        CHECK(editor.context().play().edits().places_version() == stopped);
        (void) editor.ok("component.set", set_position(guid, 1.0f));
        CHECK(editor.context().play().edits().places_version() == stopped + 1);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("play_edit_log - changed_by: a position-only move changes a /position pin, not a /rotation pin, and a "
      "whole-component place changes both") {
        // editor UX round 2, item 15 (intended change, DESIGN section 7): a member's place overlaps only the pins on
        // that member; before, a move's whole-transform place made every member's pin "changed by" it.
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Cell");
        (void) editor.ok("play.start");
        const persist_entry position =
          pin(editor, core::json::object({{"entity", guid}, {"path", "transform.position"}}));
        const persist_entry rotation =
          pin(editor, core::json::object({{"entity", guid}, {"path", "transform.rotation"}}));
        {
            const edit_origin_scope scope(editor.context().play(), edit_origin::GIZMO);
            ui_command(editor, "entity.set_transform", core::json::object({
              {"entity", guid},
              {"position", core::json::array({1.0f, 0.0f, 0.0f})},
            }));
        }
        CHECK(changed_by(editor, position) == edit_origin::GIZMO);
        CHECK(changed_by(editor, rotation) == edit_origin::NONE);
        // A whole-transform place (a batch's step) reaches every member's pin.
        (void) editor.ok("editor.batch", core::json::object({
          {"commands", core::json::array({
            core::json::object({{"cmd", "entity.set_transform"}, {"args", core::json::object({
              {"entity", guid},
              {"position", core::json::array({2.0f, 0.0f, 0.0f})},
            })}}),
          })},
        }));
        CHECK(changed_by(editor, position) == edit_origin::CLIENT);
        CHECK(changed_by(editor, rotation) == edit_origin::CLIENT);
        (void) editor.ok("play.stop");
    }

    TEST_CASE("play_edit_log - one place keeps its latest edit, and the log holds at most MAX_PLACES places") {
        editor_test::headless_editor editor = {};
        const std::string guid = editor.create_entity("Cell");
        (void) editor.ok("play.start");
        play_edit_log log = {};
        const core::json::document none = core::json::document::object();
        const command_inverse rename = {"entity.rename", core::json::object({{"entity", guid}, {"name", "Cell"}})};
        log.note(editor.context(), rename, none.root(), edit_origin::INSPECTOR);
        log.note(editor.context(), rename, none.root(), edit_origin::GIZMO);
        REQUIRE(log.edits().size() == 1);
        CHECK(log.edits()[0].origin == edit_origin::GIZMO);
        CHECK(log.edits()[0].component == "conjure.scene.name");
        CHECK(log.edits()[0].pointer.empty());
        // Whole-entity places of guids no entity carries: enough to fill the log, which forgets the oldest.
        for (usize index = 0; index < play_edit_log::MAX_PLACES + 5; ++index) {
            const std::string other = std::format("00000000-0000-0000-0000-{:012x}", index + 1);
            const command_inverse destroy = {"entity.destroy", core::json::object({{"entity", other}})};
            log.note(editor.context(), destroy, none.root(), edit_origin::CLIENT);
        }
        CHECK(log.edits().size() == play_edit_log::MAX_PLACES);
        CHECK(log.edits().back().entity.to_string() ==
          std::format("00000000-0000-0000-0000-{:012x}", play_edit_log::MAX_PLACES + 5));
        log.clear();
        CHECK(log.edits().empty());
        (void) editor.ok("play.stop");
    }
}
