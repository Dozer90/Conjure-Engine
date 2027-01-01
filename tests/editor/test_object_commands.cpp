#include "conjure/testing/doctest.h"

#include "conjure/testing/log_capture.h"

#include "editor_test_support.h"

#include "editor/core/object_commands.h"

#include "conjure/editor/selection_set.h"
#include "conjure/editor/undo_stack.h"

#include "conjure/ecs/world.h"
#include "conjure/scene/components.h"
#include "conjure/scene/scene.h"

#include <algorithm>
#include <string>
#include <string_view>

using namespace conjure;
using namespace conjure::editor;

namespace {
    using core::json::array;
    using core::json::document;
    using core::json::object;
    using editor_test::headless_editor;

    document packet(headless_editor &editor, std::string_view guid) {
        return editor.ok("entity.copy", object({{"entities", array({guid})}}));
    }

    document info(headless_editor &editor, std::string_view guid) {
        return editor.ok("entity.get", object({{"entity", guid}}));
    }

    std::string paste(headless_editor &editor, const document &copy) {
        const auto result = editor.ok("entity.paste", object({{"document", copy}}));
        REQUIRE(result.root()["guids"].size() == 1);
        return std::string(result.root()["guids"][0].as_string());
    }

    std::string child(headless_editor &editor, std::string_view parent) {
        const auto result = info(editor, parent);
        REQUIRE(result.root()["children"].size() == 1);
        return std::string(result.root()["children"][0].as_string());
    }

    void move_x(headless_editor &editor, std::string_view id, f32 x) {
        (void) editor.ok("entity.set_transform", object({{"entity", id}, {"position", array({x, 0, 0})}}));
    }

    f32 local_x(headless_editor &editor, std::string_view id) {
        return info(editor, id).root()["components"]["conjure.scene.local_transform"]["position"][0].as_f32();
    }
}

TEST_SUITE("editor/object_commands") {
    TEST_CASE("entity.copy - an inspect-only request never names an object or marks the scene changed") {
        headless_editor editor = {};
        const auto tree = editor.create_entity("Tree");
        auto &context = editor.context();
        (void) editor.ok("scene.save");
        REQUIRE_FALSE(context.scene_dirty());
        const auto revision = context.revision();
        const auto history = context.undo().revision();
        const auto kept = context.kept_scene_text();
        const auto before = editor.serialised_scene();
        const auto copied = packet(editor, tree);
        REQUIRE(objects::parse(copied.to_string(), context.components()).has_value());
        CHECK(editor.serialised_scene() == before);
        CHECK(context.revision() == revision);
        CHECK(context.undo().revision() == history);
        CHECK(context.kept_scene_text() == kept);
        CHECK_FALSE(context.scene_dirty());

        // The normal Save path assigns missing guids. An inspect-only client must never trigger it.
        auto &scene = editor.scene();
        const auto made = scene.world().create_entity();
        REQUIRE(made.has_value());
        CONJURE_REQUIRE_OK(scene.world().add<scene::local_transform>(*made, scene::local_transform{}));
        CONJURE_REQUIRE_OK(scene.set_parent(*made, ecs::NULL_ENTITY, scene::reparent_mode::KEEP_LOCAL));
        REQUIRE_FALSE(scene.guid_of(*made).has_value());
        const auto refused = editor.send("entity.copy", object({{"entities", array({tree})}}));
        CHECK_FALSE(refused.ok);
        CHECK_FALSE(scene.guid_of(*made).has_value());
        CHECK(context.revision() == revision);
        CHECK(context.undo().revision() == history);
        CHECK(context.kept_scene_text() == kept);
        CHECK_FALSE(context.scene_dirty());
    }

    TEST_CASE("entity.copy - an ordered forest pastes once with children and one reversible step") {
        headless_editor editor = {};
        const auto first = editor.create_entity("Birch");
        const auto leaf = editor.create_entity("Leaf", first);
        const auto next = editor.create_entity("Oak");
        const auto steps = editor.context().undo().size();
        const auto copy = editor.ok("entity.copy", object({{"entities", array({next, leaf, first, first})}}));
        REQUIRE(copy.root()["roots"].size() == 2);
        CHECK(copy.root()["roots"][0]["guid"].as_string() == first);
        CHECK(editor.context().undo().size() == steps);
        const auto result = editor.ok("entity.paste", object({{"document", copy}}));
        REQUIRE(result.root()["guids"].size() == 2);
        const auto a = result.root()["guids"][0].as_string();
        const auto b = result.root()["guids"][1].as_string();
        CHECK(a != first);
        CHECK(b != next);
        CHECK(info(editor, a).root()["name"].as_string() == "Birch");
        CHECK(info(editor, b).root()["name"].as_string() == "Oak");
        const auto twig = child(editor, a);
        CHECK(twig != leaf);
        CHECK(info(editor, twig).root()["name"].as_string() == "Leaf");
        CHECK(editor.context().selection().primary() == *core::uuid::parse(a));
        CHECK(editor.context().selection().guids().size() == 2);
        REQUIRE(editor.scene().roots().size() == 4);
        CHECK(editor.scene().roots()[2].entity == editor.scene().find_guid(*core::uuid::parse(a)));
        CHECK(editor.scene().roots()[3].entity == editor.scene().find_guid(*core::uuid::parse(b)));
        CHECK(editor.context().undo().size() == steps + 1);
        (void) editor.ok("history.undo");
        CHECK(editor.scene().roots().size() == 2);
        CHECK(editor.scene().find_guid(*core::uuid::parse(twig)).is_null());
        (void) editor.ok("history.redo");
        CHECK(child(editor, a) == twig);
        const auto again = editor.ok("entity.paste", object({{"document", copy}}));
        CHECK(again.root()["guids"][0].as_string() != a);
        (void) editor.ok("history.undo");
        CHECK(child(editor, a) == twig);
    }

    TEST_CASE("entity.paste - original parents and explicit destinations preserve the copied world pose") {
        headless_editor editor = {};
        const auto parent = editor.create_entity("Rig");
        const auto other = editor.create_entity("Other");
        const auto lamp = editor.create_entity("Lamp", parent);
        move_x(editor, parent, 10.0f);
        move_x(editor, lamp, 2.0f);
        const auto copy = packet(editor, lamp);
        const auto sibling = paste(editor, copy);
        CHECK(info(editor, sibling).root()["parent"].as_string() == parent);
        CHECK(local_x(editor, sibling) == 2.0f);
        move_x(editor, parent, 20.0f);
        CHECK(local_x(editor, paste(editor, copy)) == doctest::Approx(-8.0f));
        move_x(editor, other, 4.0f);
        const auto placed = editor.ok("entity.paste", object({{"document", copy}, {"parent", other}}));
        const auto id = placed.root()["guids"][0].as_string();
        CHECK(info(editor, id).root()["parent"].as_string() == other);
        CHECK(local_x(editor, id) == doctest::Approx(8.0f));
        const auto steps = editor.context().undo().size();
        CHECK(editor.fail("entity.paste", object({
          {"document", copy}, {"parent", core::uuid::generate().to_string()}
        })) == protocol_error_code::INVALID_ARGS);
        CHECK(editor.context().undo().size() == steps);
        (void) editor.ok("scene.new", object({{"name", "Other"}, {"discard", true}}));
        const auto root = paste(editor, copy);
        CHECK(info(editor, root).root()["parent"].is_null());
        CHECK(local_x(editor, root) == doctest::Approx(12.0f));
    }

    TEST_CASE("entity.paste - the scene pivot translates all roots and a sheared pose warns once") {
        headless_editor editor = {};
        const auto first = editor.create_entity("One");
        const auto second = editor.create_entity("Two");
        move_x(editor, first, 3.0f);
        move_x(editor, second, 7.0f);
        auto copy = editor.ok("entity.copy", object({{"entities", array({first, second})}}));
        const auto args = object({{"document", copy}, {"position", array({10, 2, 3})}});
        const auto placed = editor.ok("entity.paste", args);
        CHECK(local_x(editor, placed.root()["guids"][0].as_string()) == doctest::Approx(10.0f));
        CHECK(local_x(editor, placed.root()["guids"][1].as_string()) == doctest::Approx(14.0f));
        auto sheared = objects::read(copy.root(), editor.context().components());
        REQUIRE(sheared.has_value());
        for (auto &pose : sheared->roots) {
            pose.world[1][0] = 0.5f;
        }
        const auto text = objects::write(*sheared);
        REQUIRE(text.has_value());
        const auto adjusted = editor.ok("entity.paste", object({{"document", *text}, {"position", array({1, 2, 3})}}));
        CHECK(adjusted.root()["guids"].size() == 2);
        CHECK(adjusted.root()["warnings"].size() == 1);
    }

    TEST_CASE("entity.paste - only an editable scene accepts objects") {
        headless_editor editor = {};
        const auto id = editor.create_entity("Cube");
        const auto copy = packet(editor, id);
        (void) editor.ok("play.start");
        CHECK(editor.fail("entity.copy", object({{"entities", array({id})}})) == protocol_error_code::WRONG_PLAY_STATE);
        CHECK(editor.fail("entity.paste", object({{"document", copy}})) == protocol_error_code::WRONG_PLAY_STATE);
        (void) editor.ok("play.pause");
        CHECK(editor.fail("entity.paste", object({{"document", copy}})) == protocol_error_code::WRONG_PLAY_STATE);
        (void) editor.ok("play.stop");
        CHECK(paste(editor, copy) != id);
    }

    TEST_CASE("entity.paste - a connected tree keeps nested overrides and a part alone is independent") {
        headless_editor editor = {};
        const auto car = editor.create_entity("Car");
        const auto axle = editor.create_entity("Axle", car);
        const auto wheel = editor.create_entity("Wheel", axle);
        const auto tire = editor.ok("prefab.create", object({{"entity", wheel}, {"path", "wheel"}}));
        const auto vehicle = editor.ok("prefab.create", object({{"entity", car}, {"path", "car"}}));
        move_x(editor, wheel, 7.0f);
        const auto copy = paste(editor, packet(editor, car));
        const auto owner = [&](std::string_view id) {
            const auto result = info(editor, id);
            return std::string(result.root()["components"]["conjure.scene.prefab_instance"]["prefab"].as_string());
        };
        CHECK(owner(copy) == vehicle.root()["uuid"].as_string());
        const auto rim = child(editor, child(editor, copy));
        CHECK(owner(rim) == tire.root()["uuid"].as_string());
        CHECK(local_x(editor, rim) == 7.0f);
        const auto part = packet(editor, axle);
        const auto alone = editor.ok("entity.paste", object({{"document", part}, {"parent", nullptr}}));
        const auto root = alone.root()["guids"][0].as_string();
        CHECK(owner(root).empty());
        CHECK_FALSE(info(editor, root).root()["components"].contains("conjure.scene.prefab_link"));
        CHECK(owner(child(editor, root)) == tire.root()["uuid"].as_string());
        CHECK(local_x(editor, child(editor, root)) == 7.0f);
        (void) editor.ok("scene.save");
        (void) editor.ok("scene.close");
        (void) editor.ok("scene.open", object({{"path", editor_test::TEST_SCENE}}));
        CHECK(local_x(editor, child(editor, child(editor, copy))) == 7.0f);
    }

    TEST_CASE("entity.paste - a missing prefab or insufficient history refuses every root") {
        headless_editor editor = {};
        const auto id = editor.create_entity("Box");
        const auto copy = packet(editor, id);
        auto forest = objects::read(copy.root(), editor.context().components());
        REQUIRE(forest.has_value());
        auto &instance = forest->file.instances.emplace_back();
        instance.name = "Missing chair";
        instance.guid = core::uuid::generate();
        instance.prefab = core::uuid::generate();
        forest->roots.push_back({.id = instance.guid});
        const auto text = objects::write(*forest);
        REQUIRE(text.has_value());
        const auto before = editor.serialised_scene();
        const auto size = editor.context().undo().size();
        const auto failed = editor.send("entity.paste", object({{"document", *text}}));
        CHECK_FALSE(failed.ok);
        CHECK(failed.errorMessage.find("Missing chair") != std::string::npos);
        CHECK(editor.context().undo().size() == size);
        CHECK(editor.serialised_scene() == before);
        editor.context().undo().set_limits(100, 1);
        CHECK_FALSE(editor.send("entity.paste", object({{"document", copy}})).ok);
        CHECK(editor.serialised_scene() == before);
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    TEST_CASE("entity.paste - an absent texture keeps its identity and warns once") {
        headless_editor editor = {};
        const auto id = editor.create_entity("Picture");
        auto copy = packet(editor, id);
        const auto texture = core::uuid::generate().to_string();
        const auto value = object({{"texture", texture}});
        REQUIRE(copy.set_pointer("/scene/entities/0/components/conjure.renderer.sprite", value));
        const auto placed = editor.ok("entity.paste", object({{"document", copy}}));
        const auto result = info(editor, placed.root()["guids"][0].as_string());
        CHECK(result.root()["components"]["conjure.renderer.sprite"]["texture"].as_string() == texture);
        REQUIRE(placed.root()["warnings"].size() == 1);
        CHECK(placed.root()["warnings"][0].as_string().find("1 missing asset") != std::string_view::npos);
    }
#endif

#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    TEST_CASE("entity.paste - cross-root joints follow the new roots and outside links need the same opening") {
        document saved = {};
        std::string frame = {};
        {
            headless_editor editor = {};
            frame = editor.create_entity("Frame");
            const auto door = editor.create_entity("Door");
            (void) editor.ok("component.add", object({
              {"entity", door}, {"type", "joint"}, {"value", object({{"other", frame}})}
            }));
            const auto pair = editor.ok("entity.copy", object({{"entities", array({door, frame})}}));
            const auto copy = editor.ok("entity.paste", object({{"document", pair}}));
            const auto linked = editor.ok("component.get", object({
              {"entity", copy.root()["guids"][1]}, {"path", "joint"}
            }));
            CHECK(linked.root()["value"]["other"].as_string() == copy.root()["guids"][0].as_string());
            saved = packet(editor, door);
            const auto doorCopy = paste(editor, saved);
            const auto single = editor.ok("component.get", object({{"entity", doorCopy}, {"path", "joint"}}));
            CHECK(single.root()["value"]["other"].as_string() == frame);
            (void) editor.ok("entity.destroy", object({{"entity", frame}}));
            const auto orphan = editor.ok("entity.paste", object({{"document", saved}}));
            CHECK(orphan.root()["warnings"].size() == 1);
        }
        // Even an exact guid match in another editor cannot authorise the link.
        headless_editor other = {};
        (void) other.ok("entity.create", object({{"name", "Frame"}, {"guid", frame}}));
        const auto fresh = other.ok("entity.paste", object({{"document", saved}}));
        REQUIRE(fresh.root()["warnings"].size() == 1);
        CHECK(fresh.root()["warnings"][0].as_string().find("other") != std::string_view::npos);
        const auto waiting = other.ok("component.get", object({
          {"entity", fresh.root()["guids"][0]}, {"path", "joint"}
        }));
        CHECK(waiting.root()["value"]["other"].is_null());
        CHECK_FALSE(waiting.root()["value"]["toWorld"].as_bool(true));
    }
#endif

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("entity.paste - a doubled script keeps the first values with one Console warning") {
        headless_editor editor = {};
        auto copy = packet(editor, editor.create_entity("Beacon"));
        const auto row = [](i32 strength) {
            return object({{"class", "Game.Signal"}, {"fields", object({{"Strength", strength}})}});
        };
        const auto component = object({{"scripts", array({row(17), row(90)})}});
        REQUIRE(copy.set_pointer("/scene/entities/0/components/conjure.scripting.script_component", component));
        const testing::log_capture logs = {};
        const auto pasted = paste(editor, copy);
        const auto messages = logs.messages(core::log_level::WARN);
        CHECK(std::ranges::count_if(messages, [](const auto &line) {
            return line.find("Game.Signal") != std::string::npos &&
              line.find("Only the first copy was loaded.") != std::string::npos;
        }) == 1);
        const auto result = editor.ok("component.get", object({{"entity", pasted}, {"path", "script"}}));
        const auto scripts = result.root()["value"]["scripts"];
        REQUIRE(scripts.size() == 1);
        CHECK(scripts[0]["class"].as_string() == "Game.Signal");
        CHECK(scripts[0]["fields"]["Strength"].as_i64() == 17);
    }
#endif
}
