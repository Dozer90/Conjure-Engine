#include "conjure/testing/doctest.h"

#include "editor_test_support.h"

#include "editor/core/project_lists.h"
#include "conjure/core/file_lock.h"
#include "conjure/core/json/document.h"
#include "conjure/core/string_id.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/undo_stack.h"
#include "conjure/engine/engine_context.h"
#include "conjure/engine/project.h"
#include "conjure/scene/scene_manager.h"

#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
    #include "conjure/audio/audio_engine.h"
#endif
#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    #include "conjure/physics/physics_world.h"
#endif

#include <filesystem>
#include <format>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>

using namespace conjure;
using namespace conjure::editor;

namespace {
    core::json::document list_change(std::string_view text) {
        const auto patch = core::json::document::parse(text);
        CONJURE_REQUIRE_OK(patch);
        return core::json::object({{"settings", patch.value()}});
    }
}

TEST_SUITE("editor/project_lists") {
    TEST_CASE("project lists - missing prefab references keep the old name and original number") {
        project_lists lists = {};
        lists.collisions.push_back("Glass");
        lists.groups.push_back({.name = "Hits"});
        CHECK(lists.collision_label(1) == "Glass");
        CHECK(lists.collision_label(17) == "Missing · Layer 17");
        CHECK(lists.sound_label("Hits") == "Hits");
        lists.retired.set(1);
        lists.rename_group(0, "Impacts");
        CHECK(lists.collision_label(1) == "Missing · Glass (1)");
        CHECK(lists.sound_label("Hits") == "Missing · Hits");
        CHECK(lists.sound_label("") == "Master");
        lists.retired.reset(1);
        CHECK(lists.collision_label(1) == "Glass");
    }

    TEST_CASE("project lists - ignore pairs are symmetric at two and 32 and Restore keeps the slot") {
        project_lists lists = {};
        lists.collisions.push_back("Player");
        lists.set_contact(0, 1, false);
        CHECK_FALSE(lists.contact(1, 0));
        lists.set_contact(1, 0, true);
        CHECK(lists.contact(0, 1));
        while (lists.collisions.size() < 32) {
            lists.collisions.push_back(std::format("Layer {}", lists.collisions.size()));
        }
        lists.set_contact(1, 31, false);
        lists.set_contact(31, 31, false);
        lists.retired.set(1);
        lists.collisions[31] = "Bullet";
        const auto patch = lists.patch({});
        const auto section = patch.root()["extensions"]["physics_layers"];
        CHECK(section["ignore"].size() == 2);
        CHECK(section["ignore"][0][1].as_string() == "Bullet");
        engine::project_description source = {};
        source.extensions = core::json::document::from_value(patch.root()["extensions"]);
        auto reopened = project_lists::read(source);
        CONJURE_REQUIRE_OK(reopened);
        CHECK(reopened.value() == lists);
        reopened.value().retired.reset(1);
        CHECK(reopened.value().collisions[1] == "Player");
        CHECK_FALSE(reopened.value().contact(31, 1));
        CHECK_FALSE(reopened.value().contact(31, 31));
        CHECK(reopened.value().contact(31, 0));
    }

    TEST_CASE("project lists - renaming a group moves its children and preserves extension members") {
        editor_test::headless_editor_options options = {};
        options.extraProjectJson = R"("audio":{"groups":[{"name":"Music","extra":7},{"name":"A","parent":"Music"}]})";
        editor_test::headless_editor editor(options);
        const auto before = project_lists::read(editor.context().project()->description());
        CONJURE_REQUIRE_OK(before);
        auto lists = before.value();
        lists.rename_group(0, "FX");
        CHECK(lists.groups[1].parent == "FX");
        const auto settings = lists.patch(before.value());
        CHECK(settings.root()["audio"]["groups"][0]["extra"].as_i64() == 7);
        (void)editor.ok("project.set_settings", core::json::object({{"settings", settings}}));
        CHECK(editor.context().project()->description().audio.groups[1].parent == "FX");
        lists.remove_group(0);
        REQUIRE(lists.groups.size() == 1);
        CHECK(lists.groups[0].parent.empty());
        CHECK(lists.groups[0].name == "A");
    }

    TEST_CASE("project lists - cycles, a ninth level and a 32nd sound group are refused") {
        project_lists lists = {};
        for (usize index = 0; index < 8; ++index) {
            lists.groups.push_back({.name = std::to_string(index), .parent = index ? std::to_string(index - 1) : ""});
        }
        CONJURE_REQUIRE_OK(lists.validate());
        lists.groups[0].parent = "1";
        CHECK_FALSE(lists.validate().has_value());
        lists.groups[0].parent.clear();
        lists.groups.push_back({.name = "Deep", .parent = "7"});
        CHECK_FALSE(lists.validate().has_value());
        lists.groups.back().parent.clear();
        while (lists.groups.size() < 31) {
            lists.groups.push_back({.name = std::to_string(lists.groups.size())});
        }
        CONJURE_REQUIRE_OK(lists.validate());
        lists.groups.push_back({.name = "Too many"});
        CHECK_FALSE(lists.validate().has_value());
    }

    TEST_CASE("project lists - one patch updates names now and restores exact bytes with Undo") {
        editor_test::headless_editor editor = {};
        auto &context = editor.context();
        const auto file = context.project()->file_path();
        const auto original = editor_test::read_text_file(file);
        const auto first = context.undo().cursor();
        (void)editor.ok("project.set_settings", list_change(R"({
            "layers":["","Pickup"],"audio":{"groups":[{"name":"FX"}]},
            "extensions":{"physics_layers":{"names":["default","Glass"],"retired":[1]}}
        })"));
        CHECK(context.undo().cursor() == first + 1);
        CHECK(context.scene_manager().layers().name(1).view() == "Pickup");
        (void)editor.ok("history.undo");
        CHECK(editor_test::read_text_file(file) == original);
        CHECK(context.scene_manager().layers().name(1).is_null());
        (void)editor.ok("history.redo");
        CHECK(context.scene_manager().layers().name(1).view() == "Pickup");
        CHECK(context.project()->description().audio.groups.size() == 1);
        CHECK(context.project()->description().extensions.root()["physics_layers"]["retired"][0].as_u64() == 1);
    }

    TEST_CASE("project lists - the sibling lock protects Apply, Undo and Redo and a retry succeeds") {
        editor_test::headless_editor editor = {};
        const auto root = editor.project_directory();
        const auto patch = list_change(R"({"layers":["Pickup"]})");
        for (const auto command : {"project.set_settings", "history.undo", "history.redo"}) {
            CAPTURE(command);
            const auto file = root / "project.cnjr";
            const auto before = editor_test::read_text_file(file);
            const auto cursor = editor.context().undo().cursor();
            const auto path = root / ".conjure" / "project.json.lock";
            auto locked = core::file_lock::try_acquire(path, core::file_lock_open::CREATE);
            CONJURE_REQUIRE_OK(locked);
            REQUIRE(locked.value().held());
            const auto args = std::string_view(command) == "project.set_settings"
              ? patch : core::json::document::object();
            CHECK_FALSE(editor.send(command, args).ok);
            CHECK(editor_test::read_text_file(file) == before);
            CHECK(editor.context().undo().cursor() == cursor);
            locked.value().release();
            (void)editor.ok(command, args);
            CHECK(editor_test::read_text_file(file) != before);
            CHECK_FALSE(std::filesystem::exists(root / "project.json.lock"));
        }
    }

    TEST_CASE("project lists - two editors cannot merge a changed pair with a rename during Apply or history") {
        editor_test::headless_editor_options options = {};
        options.extraProjectJson = R"("extensions":{"physics_layers":{"names":["Floor","Player"]}})";
        editor_test::headless_editor editor(options);
        const auto file = editor.context().project()->file_path();
        const auto rename = list_change(R"({"extensions":{"physics_layers":{"names":["Floor","Enemy"]}}})");
        bool applied = false;
        bool redo = false;
        SUBCASE("Apply") {}
        SUBCASE("Undo") {
            applied = true;
        }
        SUBCASE("Redo") {
            applied = true;
            redo = true;
        }
        if (applied) {
            (void)editor.ok("project.set_settings", rename);
        }
        if (redo) {
            (void)editor.ok("history.undo");
        }
        auto outside = editor.context().project()->to_json();
        const auto pairs = core::json::document::parse(R"([["Floor","Floor"]])");
        CONJURE_REQUIRE_OK(pairs);
        REQUIRE(outside.set_pointer("/extensions/physics_layers/ignore", pairs.value()));
        CONJURE_REQUIRE_OK(outside.write_file(file, true));
        const auto before = editor_test::read_text_file(file);
        if (applied) {
            (void)editor.send(redo ? "history.redo" : "history.undo");
        } else {
            CHECK_FALSE(editor.send("project.set_settings", rename).ok);
        }
        CHECK(editor_test::read_text_file(file) == before);
    }

    TEST_CASE("project lists - project.open, project.close and quit identify unsaved lists alongside pending import "
      "files") {
        editor_test::headless_editor editor = {};
        const auto other = (editor.project_directory() / "second").generic_string();
        (void) editor.ok("project.create", core::json::object({{"path", other}, {"name", "Second"}}));
        const auto lists = std::make_shared<editor_context::pending_list_query>([](editor_context &) {
            return "Apply changes to Sound Groups and Collision Layers?";
        });
        editor.context().set_pending_list_query(lists);
        const auto files = std::make_shared<editor_context::pending_import_query>([](editor_context &) {
            return "assets://first.png, assets://other.png";
        });
        SUBCASE("hidden project settings only") {
            CHECK(editor.context().pending_import_files().empty());
        }
        SUBCASE("several assets and a project list") {
            editor.context().set_pending_import_query(files);
        }
        const auto waiting = editor.context().pending_import_files();
        for (const auto command : {"project.open", "project.close", "editor.quit"}) {
            const auto args = std::string_view(command) == "project.open"
              ? core::json::object({{"path", other}}) : core::json::document::object();
            const auto refused = editor.send(command, args);
            CHECK_FALSE(refused.ok);
            CHECK(refused.errorMessage.find("Sound Groups") != std::string::npos);
            CHECK(refused.errorMessage.find("Collision Layers") != std::string::npos);
            CHECK(refused.errorMessage.find("discard: true") != std::string::npos);
            if (!waiting.empty()) {
                CHECK(refused.errorMessage.find("assets://first.png") != std::string::npos);
                CHECK(refused.errorMessage.find("assets://other.png") != std::string::npos);
            }
        }
        (void) editor.ok("editor.quit", core::json::object({{"discard", true}}));
    }

    TEST_CASE("project lists - Play and Pause refuse list edits but keep ordinary settings editable") {
        editor_test::headless_editor editor = {};
        (void)editor.ok("play.start");
        for (int pass = 0; pass < 2; ++pass) {
            if (pass == 1) {
                (void)editor.ok("play.pause");
            }
            for (const auto text : {
              R"({"layers":["Pickup"]})", R"({"audio":{"groups":[{"name":"FX"}]}})",
              R"({"extensions":{"physics_layers":{"names":["Floor"]}}})"
            }) {
                const auto response = editor.send("project.set_settings", list_change(text));
                CHECK_FALSE(response.ok);
                CHECK(response.errorCode == protocol_error_code::WRONG_PLAY_STATE);
            }
        }
        (void)editor.ok("project.set_settings", list_change(R"({"window":{"width":832}})"));
        (void)editor.ok("play.stop");
        CHECK(editor.context().project()->description().window.width == 832);
    }

#if defined(CONJURE_WITH_AUDIO) && CONJURE_WITH_AUDIO
    TEST_CASE("project lists - groups refresh only on the next Play and Undo restores the earlier tree") {
        editor_test::headless_editor editor = {};
        auto *sound = editor.context().engine_context().audio;
        REQUIRE(sound != nullptr);
        const auto name = core::string_id::intern("FX");
        (void)editor.ok("project.set_settings", list_change(R"({"audio":{"groups":[{"name":"FX","gain":0.5}]}})"));
        CHECK_FALSE(sound->find_group(name).is_valid());
        (void)editor.ok("play.start");
        const auto group = sound->find_group(name);
        REQUIRE(group.is_valid());
        CHECK(sound->group(group)->gain == 0.5f);
        sound->set_group_gain(group, 0.0f);
        (void)editor.ok("play.stop");
        (void)editor.ok("history.undo");
        CHECK(sound->find_group(name) == group);
        (void)editor.ok("play.start");
        CHECK_FALSE(sound->find_group(name).is_valid());
        (void)editor.ok("play.stop");
    }
#endif

#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
    TEST_CASE("project lists - Edit rays see changed collision layers after Play and through history") {
        editor_test::headless_editor_options options = {};
        options.extraProjectJson = R"("extensions":{"physics_layers":{"names":["Floor","Player"]}})";
        editor_test::headless_editor editor(options);
        (void)editor.ok("play.start");
        (void)editor.ok("play.stop");
        auto &simulation = CONJURE_REQUIRE_NOT_NULL(editor.context().physics());
        const auto box = editor.create_entity("Box");
        (void)editor.ok("component.add", core::json::object({
          {"entity", box}, {"type", "rigid_body"}, {"value", core::json::object({{"layer", 1}})}
        }));
        (void)editor.ok("component.add", core::json::object({{"entity", box}, {"type", "box_collider"}}));
        const auto check_ray = [&](std::string_view name) {
            const auto hit = editor.ok("physics.raycast", core::json::object({
              {"origin", core::json::array({0.0f, 0.0f, 5.0f})}, {"direction", core::json::array({0.0f, 0.0f, -1.0f})},
              {"layers", core::json::array({name})}
            }));
            CHECK(hit.root()["guid"].as_string() == box);
            CHECK(hit.root()["layer"].as_string() == name);
            CHECK(simulation.layers().name(1).view() == "Player");
            CHECK(simulation.body_count() == 0);
        };
        check_ray("Player");
        (void)editor.ok("project.set_settings", list_change(R"({
          "extensions":{"physics_layers":{"names":["Floor","Hero","Props"],"ignore":[["Hero","Props"]]}}
        })"));
        check_ray("Hero");
        const auto edited = editor.context().query_physics();
        CONJURE_REQUIRE_OK(edited);
        CHECK(edited.value()->layers().name(2).view() == "Props");
        CHECK_FALSE(edited.value()->layers().collides(1, 2));
        (void)editor.ok("history.undo");
        check_ray("Player");
        (void)editor.ok("history.redo");
        check_ray("Hero");
    }

    TEST_CASE("project lists - Edit rereads an outside rename with the same size and write time") {
        editor_test::headless_editor_options options = {};
        options.extraProjectJson = R"("extensions":{"physics_layers":{"names":["Floor","Player"]}})";
        editor_test::headless_editor editor(options);
        const auto file = editor.context().project()->file_path();
        auto outside = editor_test::read_text_file(file);
        constexpr std::string_view PREVIOUS = "\"Player\"";
        const auto from = outside.find(PREVIOUS);
        REQUIRE(from != std::string::npos);
        std::error_code error = {};
        const auto written = std::filesystem::last_write_time(file, error);
        REQUIRE_FALSE(error);
        const auto before = editor.context().query_physics();
        CONJURE_REQUIRE_OK(before);
        REQUIRE(before.value()->layers().name(1).view() == "Player");
        const auto revision = editor.context().revision();
        const auto cursor = editor.context().undo().cursor();
        outside.replace(from, PREVIOUS.size(), "\"Bullet\"");
        editor_test::write_file_with_folders(file, outside);
        std::filesystem::last_write_time(file, written, error);
        REQUIRE_FALSE(error);
        const auto after = editor.context().query_physics();
        CONJURE_REQUIRE_OK(after);
        CHECK(after.value()->layers().name(1).view() == "Bullet");
        CHECK(editor.context().revision() == revision);
        CHECK(editor.context().undo().cursor() == cursor);
        CHECK(editor_test::read_text_file(file) == outside);
        CHECK(editor.context().project()->description().extensions.root()["physics_layers"]["names"][1].as_string()
          == "Player");
    }

    TEST_CASE("project lists - a failed layer read never returns a stale Edit result and can be retried") {
        editor_test::headless_editor editor = {};
        const auto file = editor.context().project()->file_path();
        const auto original = editor_test::read_text_file(file);
        (void)editor.ok("play.start");
        (void)editor.ok("play.pause");
        editor_test::write_file_with_folders(file, "{");
        const auto paused = editor.context().query_physics();
        CONJURE_REQUIRE_OK(paused);
        CHECK(paused.value() == editor.context().physics());
        (void)editor.ok("play.stop");
        CHECK_FALSE(editor.context().query_physics().has_value());
        editor_test::write_file_with_folders(file, original);
        CONJURE_REQUIRE_OK(editor.context().query_physics());
        auto broken = editor.context().project()->to_json();
        REQUIRE(broken.set_pointer("/extensions/physics_layers", core::json::object({{"names", 1}})));
        CONJURE_REQUIRE_OK(broken.write_file(file, true));
        CHECK_FALSE(editor.context().query_physics().has_value());
        editor_test::write_file_with_folders(file, original);
        CONJURE_REQUIRE_OK(editor.context().query_physics());
    }

    TEST_CASE("project lists - the same physics service takes new collision rules at Play and Restore") {
        editor_test::headless_editor editor = {};
        auto *world = editor.context().physics();
        REQUIRE(world != nullptr);
        const auto player = core::string_id::intern("Player");
        (void)editor.ok("project.set_settings", list_change(R"({
          "extensions":{"physics_layers":{"names":["Floor","Player","Bullet"],"ignore":[["Player","Bullet"]]}}
        })"));
        CHECK_FALSE(world->layers().find(player).has_value());
        (void)editor.ok("play.start");
        CHECK(world == editor.context().physics());
        CHECK(world->layers().find(player) == 1);
        CHECK_FALSE(world->layers().collides(2, 1));
        (void)editor.ok("play.stop");
        (void)editor.ok("project.set_settings", list_change(R"({"extensions":{"physics_layers":{"retired":[1]}}})"));
        CHECK(world->layers().find(player) == 1);
        (void)editor.ok("play.start");
        CHECK_FALSE(world->layers().find(player).has_value());
        (void)editor.ok("play.stop");
        (void)editor.ok("history.undo");
        (void)editor.ok("play.start");
        CHECK(world->layers().find(player) == 1);
        CHECK_FALSE(world->layers().collides(2, 1));
        (void)editor.ok("play.stop");
    }
#endif

    TEST_CASE("project lists - invalid names, pairs and parents publish nothing") {
        editor_test::headless_editor editor = {};
        const auto file = editor.context().project()->file_path();
        const auto original = editor_test::read_text_file(file);
        const auto first = editor.context().undo().cursor();
        for (const auto text : {
          R"({"layers":["Player","Player"]})", R"({"layers":[" "]})",
          R"({"audio":{"groups":[{"name":"Master"}]}})", R"({"audio":{"groups":[{"name":"A","parent":"A"}]}})",
          R"({"extensions":{"physics_layers":{"names":["A"],"ignore":[["A","B"]]}}})",
          R"({"extensions":{"physics_layers":{"names":["A"],"retired":[0]}}})"
        }) {
            CAPTURE(text);
            const auto error = editor.send("project.set_settings", list_change(text));
            CHECK_FALSE(error.ok);
            CHECK(editor_test::read_text_file(file) == original);
            CHECK(editor.context().undo().cursor() == first);
        }
    }
}
