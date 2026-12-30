#include "conjure/testing/doctest.h"

#include "conjure/testing/folder_link.h"
#include "conjure/testing/log_capture.h"
#include "conjure/testing/temp_directory.h"

#include "editor_test_support.h"

#include "editor/core/starter_content.h"
#include "editor/ui/new_project_form.h"

#include "conjure/assets/asset_manager.h"
#include "conjure/core/json/document.h"
#include "conjure/core/log.h"
#include "conjure/core/types.h"
#include "conjure/core/uuid.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/ecs/entity.h"
#include "conjure/ecs/world.h"
#include "conjure/editor/background_imports.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/protocol/protocol_message.h"
#include "conjure/engine/application.h"
#include "conjure/engine/engine_time.h"
#include "conjure/engine/project.h"
#include "conjure/scene/components.h"
#include "conjure/scene/scene.h"
#include "conjure/scene/scene_manager.h"

#include <array>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>

using namespace conjure;
using namespace conjure::editor;

namespace {
    constexpr std::string_view PROJECT_IGNORE =
      "# Ignore local editor files and build output.\n/.conjure/\n/.vs/\n/bin/\n/obj/\n";

    [[nodiscard]] core::json::document create_args(const std::filesystem::path &root) {
        return core::json::object({{"path", root.generic_string()}, {"name", "Adventure"}});
    }

}

TEST_SUITE("editor/starter_content") {
    TEST_CASE("starter_pack - a partial click completes the pack without unlocking or enabling items") {
        const std::array group = {
            starter::item{.id = "one"},
            starter::item{.id = "two"},
            starter::item{.id = "locked"},
            starter::item{.id = "broken", .problem = "Not installed"},
        };
        const starter::sources needs = {{"locked", "2D Game"}};
        starter::choices picked = {"one", "another pack"};
        const editor::ui::starter_pack partial(group, picked, needs);
        CHECK(partial.checked == 2);
        CHECK(partial.canAdd);
        partial.toggle(picked, needs);
        CHECK((picked == starter::choices{"one", "two", "another pack"}));
        const editor::ui::starter_pack full(group, picked, needs);
        CHECK(full.checked == 3);
        CHECK_FALSE(full.canAdd);
        CHECK(full.canRemove);
        full.toggle(picked, needs);
        CHECK(picked == starter::choices{"another pack"});
        const editor::ui::starter_pack rest(group, picked, needs);
        CHECK(rest.checked == 1);
        CHECK_FALSE(rest.canRemove);
    }

    TEST_CASE("project.create - a late refusal removes only its own empty path back to the first existing folder") {
        testing::temp_directory temporary = {};
        const auto existing = temporary.path() / "Existing";
        REQUIRE(std::filesystem::create_directory(existing));
        const auto first = existing / "New";
        const auto root = first / "Games" / "Woods";
        {
            support::new_project_path folders;
            const auto fresh = folders.create(root);
            CONJURE_REQUIRE_OK(fresh);
            REQUIRE(fresh.value());
            REQUIRE(std::filesystem::is_directory(root));
            // Another process takes a name before publication. This attempt cannot commit.
            editor_test::write_file_with_folders(root / "Woods.cnjr", "mine");
            CHECK_FALSE(support::publish_created_project(root, {}, "Woods.cnjr", "{}").has_value());
            REQUIRE(std::filesystem::remove(root / "Woods.cnjr"));
        }
        CHECK_FALSE(std::filesystem::exists(first));
        CHECK(std::filesystem::is_directory(existing));
    }

    TEST_CASE("project.create - a failed attempt leaves a new neighbour or a replacement directory alone") {
        testing::temp_directory temporary = {};
        const auto first = temporary.path() / "New";
        const auto root = first / "Game";
        const auto moved = temporary.path() / "Moved";
        {
            support::new_project_path folders;
            CONJURE_REQUIRE_OK(folders.create(root));
            SUBCASE("a file arrived in the parent") {
                editor_test::write_file_with_folders(first / "Mine", "keep");
            }
            SUBCASE("an empty folder took its place") {
                std::error_code error = {};
                std::filesystem::rename(first, moved, error);
                REQUIRE_FALSE(error);
                REQUIRE(std::filesystem::create_directory(first));
            }
        }
        CHECK(std::filesystem::is_directory(first));
        CHECK_FALSE(std::filesystem::exists(root));
        if (std::filesystem::exists(moved)) {
            CHECK(std::filesystem::is_directory(moved / "Game"));
        } else {
            CHECK(editor_test::read_text_file(first / "Mine") == "keep");
        }
    }

    TEST_CASE("project.create - an empty parent kept after publication belongs to the user") {
        testing::temp_directory temporary = {};
        const auto root = temporary.path() / "New/Game";
        {
            support::new_project_path created;
            CONJURE_REQUIRE_OK(created.create(root));
            created.keep();
        }
        CHECK(std::filesystem::is_directory(root));
    }

    TEST_CASE("project.create - a successful creation keeps new parents and the project") {
        testing::temp_directory temporary = {};
        editor_test::headless_editor editor = {};
        const auto root = temporary.path() / "New/Games/Woods";
        (void) editor.ok("project.create", create_args(root));
        CHECK(std::filesystem::is_regular_file(root / "Adventure.cnjr"));
        support::new_project_path existing;
        const auto fresh = existing.create(root);
        CONJURE_REQUIRE_OK(fresh);
        CHECK_FALSE(fresh.value());
    }

    TEST_CASE("project.create - only the new project gets root Git rules with LF endings") {
        testing::temp_directory temporary = {};
        editor_test::headless_editor editor = {};
        const auto root = temporary.path() / "Game";
        auto args = create_args(root);
        SUBCASE("no template") {}
        SUBCASE("empty scene in an existing folder") {
            REQUIRE(std::filesystem::create_directory(root));
            args.set("template", "empty");
        }
#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER && defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
        SUBCASE("simple scene") {
            args.set("template", "simple");
        }
#endif
        (void) editor.ok("project.create", args);
        CHECK(editor_test::read_text_file(root / ".gitignore") == PROJECT_IGNORE);
        CHECK_FALSE(std::filesystem::exists(editor.project_directory() / ".gitignore"));
        CHECK(editor.fail("project.create", args) == protocol_error_code::INVALID_ARGS);
        CHECK(editor_test::read_text_file(root / ".gitignore") == PROJECT_IGNORE);
    }

    TEST_CASE("project.create - keep existing Git rules silently even in an empty file") {
        testing::temp_directory temporary = {};
        editor_test::headless_editor editor = {};
        const auto root = temporary.path() / "Game";
        const auto ignore = root / ".gitignore";
        std::string_view original = "# mine\r\n/records/\r\n!records/example";
        SUBCASE("custom rules") {}
        SUBCASE("empty file") {
            original = "";
        }
        editor_test::write_file_with_folders(ignore, original);
        const auto before = core::vfs::identify_native_file(ignore);
        CONJURE_REQUIRE_OK(before);
        const auto created = editor.ok("project.create", create_args(root / "Chosen.cnjr"));
        CHECK(created.root()["trust"].as_string() == "untrusted");
        const auto after = core::vfs::identify_native_file(ignore);
        CONJURE_REQUIRE_OK(after);
        CHECK(after.value().same_file_and_time(before.value()));
        CHECK(editor_test::read_text_file(ignore) == original);
        CHECK_FALSE(editor.log().contains(core::log_level::WARN, ".gitignore"));
    }

    TEST_CASE("project.create - a dangling link occupies the Git ignore name") {
        testing::temp_directory temporary = {};
        editor_test::headless_editor editor = {};
        const auto root = temporary.path() / "Game";
        const auto target = temporary.path() / "Outside";
        const auto ignore = root / ".gitignore";
        REQUIRE(std::filesystem::create_directory(root));
        REQUIRE(std::filesystem::create_directory(target));
        const auto reason = testing::link_folder(target, ignore);
        REQUIRE_MESSAGE(reason.empty(), reason);
        REQUIRE(std::filesystem::remove(target));
        (void) editor.ok("project.create", create_args(root));
        const auto kind = core::vfs::native_kind_of(ignore);
        CONJURE_REQUIRE_OK(kind);
        CHECK(kind.value() == core::vfs::native_entry_kind::LINK);
        CHECK_FALSE(std::filesystem::exists(target));
        REQUIRE(std::filesystem::create_directory(target));
        CHECK(std::filesystem::equivalent(ignore, target));
    }

    TEST_CASE("project.create - no selected items leaves a bare project bare") {
        testing::temp_directory temporary = {};
        editor_test::headless_editor editor = {};
        const auto root = temporary.path() / "Game";
        auto args = create_args(root);
        args.set("starter", core::json::array({}));
        const auto created = editor.ok("project.create", args);
        CHECK(created.root()["startupScene"].as_string().empty());
        CHECK_FALSE(std::filesystem::exists(root / "assets/Starter"));
        CHECK_FALSE(std::filesystem::exists(root / "assets/scripts/Starter"));
    }

    TEST_CASE("project.create - starter IDs are checked before making a project folder") {
        testing::temp_directory temporary = {};
        editor_test::headless_editor editor = {};
        const auto root = temporary.path() / "Game";
        auto args = create_args(root);
        SUBCASE("an unknown item") {
            args.set("starter", core::json::array({"pictures.star", "../Star"}));
        }
        SUBCASE("a project in place of an item") {
            args.set("starter", core::json::array({"game-2d"}));
        }
        SUBCASE("a number in place of an ID") {
            args.set("starter", core::json::array({1}));
        }
        CHECK(editor.fail("project.create", args) == protocol_error_code::INVALID_ARGS);
        CHECK_FALSE(std::filesystem::exists(root));
    }

    TEST_CASE("project.create - starter sources wait for Play to stop") {
        testing::temp_directory temporary = {};
        editor_test::headless_editor editor = {};
        const auto root = temporary.path() / "Game";
        auto args = create_args(root);
        args.set("starter", core::json::array({"pictures.player"}));
        (void) editor.ok("play.start");
        CHECK(editor.fail("project.create", args) == protocol_error_code::WRONG_PLAY_STATE);
        CHECK_FALSE(std::filesystem::exists(root));
        (void) editor.ok("play.stop");
    }

    TEST_CASE("project.create - a late collision rolls back just the files we published") {
        testing::temp_directory temporary = {};
        const auto root = temporary.path();
        const starter::sources files = {
            {"assets/a", "first"},
            {"assets/a.meta", "sidecar"},
            {"assets/b", "last"},
        };
        editor_test::write_file_with_folders(root / "assets/mine", "original");
        SUBCASE("occupied source") {
            editor_test::write_file_with_folders(root / "assets/b", "somebody else");
        }
        SUBCASE("another project arrived before the final rename") {
            editor_test::write_file_with_folders(root / "Other.cnjr", "somebody else");
        }
        const auto result = support::publish_created_project(root, files, "Adventure.cnjr", "{}");
        REQUIRE_FALSE(result.has_value());
        CHECK_FALSE(std::filesystem::exists(root / "Adventure.cnjr"));
        CHECK_FALSE(std::filesystem::exists(root / ".gitignore"));
        CHECK_FALSE(std::filesystem::exists(root / "assets/a"));
        CHECK_FALSE(std::filesystem::exists(root / "assets/a.meta"));
        CHECK(editor_test::read_text_file(root / "assets/mine") == "original");
        if (std::filesystem::exists(root / "Other.cnjr")) {
            CHECK(editor_test::read_text_file(root / "Other.cnjr") == "somebody else");
            CHECK_FALSE(std::filesystem::exists(root / "assets/b"));
        } else {
            CHECK(editor_test::read_text_file(root / "assets/b") == "somebody else");
        }
    }

    TEST_CASE("project.create - a late collision rolls back only our Git rules and permits retry") {
        testing::temp_directory temporary = {};
        const auto root = temporary.path();
        const auto ignore = root / ".gitignore";
        const auto occupied = root / "assets/last";
        const starter::sources files = {{"assets/first", "first"}, {"assets/last", "last"}};
        editor_test::write_file_with_folders(occupied, "mine");
        SUBCASE("new rules") {}
        SUBCASE("identical rules already belonged to the user") {
            editor_test::write_file_with_folders(ignore, PROJECT_IGNORE);
        }
        const bool existing = std::filesystem::exists(ignore);
        const auto failed = support::publish_created_project(root, files, "Game.cnjr", "{}");
        REQUIRE_FALSE(failed.has_value());
        CHECK(std::filesystem::exists(ignore) == existing);
        if (existing) {
            CHECK(editor_test::read_text_file(ignore) == PROJECT_IGNORE);
        }
        CHECK_FALSE(std::filesystem::exists(root / "assets/first"));
        CHECK_FALSE(std::filesystem::exists(root / "Game.cnjr"));
        CHECK(editor_test::read_text_file(occupied) == "mine");
        REQUIRE(std::filesystem::remove(occupied));
        CONJURE_REQUIRE_OK(support::publish_created_project(root, files, "Game.cnjr", "{}"));
        CHECK(editor_test::read_text_file(ignore) == PROJECT_IGNORE);
        CHECK(editor_test::read_text_file(root / "Game.cnjr") == "{}");
    }

#if defined(CONJURE_WITH_RENDERER) && CONJURE_WITH_RENDERER
    TEST_CASE("create_project - the start screen can copy a selection without a mounted project") {
        namespace flow = editor::ui::project_flow;
        testing::temp_directory temporary = {};
        editor_test::headless_editor_options options = {};
        options.withProject = false;
        editor_test::headless_editor editor(options);
        const auto root = temporary.path() / "Game";
        const std::array<std::string, 1> picked = {"materials.planks"};
        CONJURE_REQUIRE_OK(flow::create_project(editor.context(), root, "Game", flow::project_template::EMPTY, picked));
        CHECK(std::filesystem::exists(root / "Game.cnjr"));
        CHECK(editor_test::read_text_file(root / ".gitignore") == PROJECT_IGNORE);
        CHECK(std::filesystem::exists(root / "assets/Starter/Materials/Planks.cmat"));
        CHECK(std::filesystem::exists(root / "assets/Starter/Pictures/Planks.jxl"));
        CHECK(flow::template_id(flow::project_template::GAME_2D) == "game-2d");
        CHECK(flow::template_id(flow::project_template::FIRST_PERSON) == "first-person");
    }

    TEST_CASE("project.create - two owners get independent sources with the same starter IDs") {
        testing::temp_directory temporary = {};
        editor_test::headless_editor editor = {};
        const auto installed = editor.context().engine().engine_directory() / "starter";
        const auto catalogue = starter::read(installed);
        CONJURE_REQUIRE_OK(catalogue);
        REQUIRE(catalogue.value().entries.size() == 35);
        const auto first = temporary.path() / "One";
        const auto second = temporary.path() / "Two";
        for (const auto &root : {first, second}) {
            auto args = create_args(root);
            args.set("starter", core::json::array({"materials.checker", "materials.checker"}));
            (void) editor.ok("project.create", args);
            CHECK_FALSE(std::filesystem::exists(root / "assets/Starter/Pictures/Stone.jxl"));
            CHECK_FALSE(std::filesystem::exists(root / "assets/scenes/main.scene.json"));
            for (const auto *file : {"Materials/Checker.cmat", "Pictures/Checker.jxl"}) {
                const auto path = std::filesystem::path("assets/Starter") / file;
                const auto meta = std::filesystem::path("assets/Starter") / (std::string(file) + ".meta");
                CHECK(editor_test::read_text_file(root / path) == editor_test::read_text_file(installed / path));
                CHECK(editor_test::read_text_file(root / meta) == editor_test::read_text_file(installed / meta));
            }
        }
        const auto material = "assets/Starter/Materials/Checker.cmat";
        const auto original = editor_test::read_text_file(first / material);
        editor_test::write_file_with_folders(first / material, "edited");
        CHECK(editor_test::read_text_file(second / material) == original);
        CHECK(editor_test::read_text_file(installed / material) == original);
    }

    TEST_CASE("starter - a selection locks only its required pictures until released") {
        editor_test::headless_editor editor = {};
        const auto root = editor.context().engine().engine_directory() / "starter";
        const auto loaded = starter::read(root);
        CONJURE_REQUIRE_OK(loaded);
        const auto &items = loaded.value();
        CHECK(items.required_by({}, {}).empty());
        const auto locked = items.required_by({}, {"materials.stone", "pictures.heart"});
        REQUIRE(locked.size() == 1);
        REQUIRE(locked.contains("pictures.stone"));
        CHECK(locked.at("pictures.stone") == "Stone");
        CHECK(items.required_by({}, {"pictures.heart"}).empty());
    }

    TEST_CASE("starter - the importer finds a material texture even without the displayed requirement") {
        editor_test::headless_editor editor = {};
        const auto root = editor.context().engine().engine_directory() / "starter";
        auto loaded = starter::read(root);
        CONJURE_REQUIRE_OK(loaded);
        for (auto &item : loaded.value().entries) {
            item.needs.clear();
        }
        const auto files = starter::prepare(editor.context(), loaded.value(), {}, {"materials.stone"});
        CONJURE_REQUIRE_OK(files);
        CHECK(files.value().contains("assets/Starter/Pictures/Stone.jxl"));
        CHECK(files.value().contains("assets/Starter/Pictures/Stone.jxl.meta"));
        CHECK(files.value().size() == 4);
    }

    TEST_CASE("starter - a damaged picture disables its material but leaves other choices available") {
        testing::temp_directory temporary = {};
        editor_test::headless_editor editor = {};
        const auto root = editor.context().engine().engine_directory() / "starter";
        const auto copied = temporary.path() / "starter";
        std::error_code error = {};
        std::filesystem::copy(root, copied, std::filesystem::copy_options::recursive, error);
        REQUIRE_FALSE(error);
        const auto picture = copied / "assets/Starter/Pictures/Checker.jxl";
        SUBCASE("edited bytes") {
            editor_test::write_file_with_folders(picture, "changed");
        }
        SUBCASE("missing sidecar") {
            REQUIRE(std::filesystem::remove(copied / "assets/Starter/Pictures/Checker.jxl.meta", error));
        }
        const auto available = starter::read(copied);
        CONJURE_REQUIRE_OK(available);
        const auto *material = available.value().find("materials.checker");
        const auto *star = available.value().find("pictures.star");
        REQUIRE(material != nullptr);
        REQUIRE(star != nullptr);
        CHECK_FALSE(material->problem.empty());
        CHECK(star->problem.empty());
        CHECK_FALSE(starter::prepare(editor.context(), available.value(), {}, {"materials.checker"}).has_value());
    }

    TEST_CASE("project.create - existing paths and IDs stop copying before any write") {
        testing::temp_directory temporary = {};
        editor_test::headless_editor editor = {};
        const auto installed = editor.context().engine().engine_directory() / "starter";
        const auto root = temporary.path() / "Game";
        const auto pictures = root / "assets/Starter/Pictures";
        std::filesystem::path occupied = {};
        SUBCASE("case alias") {
            occupied = pictures / "STAR.jxl";
            editor_test::write_file_with_folders(occupied, "mine");
        }
        SUBCASE("orphan sidecar") {
            occupied = pictures / "Star.jxl.meta";
            const auto meta = installed / "assets/Starter/Pictures/Player.jxl.meta";
            editor_test::write_file_with_folders(occupied, editor_test::read_text_file(meta));
        }
        SUBCASE("another source already holds that ID") {
            occupied = root / "assets/Other.jxl.meta";
            const auto meta = installed / "assets/Starter/Pictures/Star.jxl.meta";
            editor_test::write_file_with_folders(occupied, editor_test::read_text_file(meta));
        }
        SUBCASE("redirected ancestor") {
            std::error_code failure = {};
            REQUIRE(std::filesystem::create_directories(root / "assets/Starter", failure));
            occupied = temporary.path() / "Outside/Existing";
            editor_test::write_file_with_folders(occupied, "mine");
            const auto reason = testing::link_folder(occupied.parent_path(), pictures);
            REQUIRE_MESSAGE(reason.empty(), reason);
        }
        SUBCASE("a redirected neighbour can hide a sidecar even when no starter path goes through it") {
            std::error_code failure = {};
            REQUIRE(std::filesystem::create_directories(root / "assets", failure));
            occupied = temporary.path() / "Outside/Existing";
            editor_test::write_file_with_folders(occupied, "mine");
            const auto reason = testing::link_folder(occupied.parent_path(), root / "assets/Other");
            REQUIRE_MESSAGE(reason.empty(), reason);
        }
        const auto original = editor_test::read_text_file(occupied);
        auto args = create_args(root);
        args.set("starter", core::json::array({"pictures.star", "pictures.heart"}));
        CHECK(editor.fail("project.create", args) == protocol_error_code::INVALID_ARGS);
        CHECK(editor_test::read_text_file(occupied) == original);
        CHECK_FALSE(std::filesystem::exists(root / "Adventure.cnjr"));
        CHECK_FALSE(std::filesystem::exists(root / ".conjure"));
        CHECK_FALSE(std::filesystem::exists(pictures / "Heart.jxl"));
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("project.create - a game template keeps its scene and script under the chosen name") {
        testing::temp_directory temporary = {};
        editor_test::headless_editor editor = {};
        const auto root = temporary.path() / "Game";
        auto args = create_args(root);
        std::string game = "game-2d";
        std::string script = "CollectStars";
#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
        SUBCASE("first person") {
            game = "first-person";
            script = "ClimbSteps";
            args.set("starter", core::json::array({"materials.grass", "scripts.fly-camera"}));
        }
        SUBCASE("2D game")
#endif
        {
            args.set("starter", core::json::array({"pictures.player", "scripts.fly-camera"}));
        }
        args.set("template", game);
        const auto created = editor.ok("project.create", args);
        CHECK(created.root()["startupScene"].as_string() == "scenes/main.scene.json");
        const auto installed = editor.context().engine().engine_directory() / "starter/templates" / game;
        const auto project = engine::project::load(root);
        CONJURE_REQUIRE_OK(project);
        CHECK(project.value().description().name == "Adventure");
        CHECK(std::filesystem::exists(root / "Adventure.cnjr"));
        CHECK(editor_test::read_text_file(root / ".gitignore") == PROJECT_IGNORE);
        CHECK(std::filesystem::exists(root / "assets/scripts/Starter/FlyCamera.cs"));
        CHECK(std::filesystem::exists(root / "assets/scripts/Starter" / (script + ".cs")));
        const auto scene = "assets/scenes/main.scene.json";
        CHECK(editor_test::read_text_file(root / scene) == editor_test::read_text_file(installed / scene));
        CHECK(editor_test::read_text_file(root / scene).find("Game.Starter." + script) != std::string::npos);
        const auto saved = core::json::document::parse(editor_test::read_text_file(root / scene));
        CONJURE_REQUIRE_OK(saved);
        const auto entities = saved.value().root()["archive"]["entities"];
        usize mainCameras = 0;
        for (usize index = 0; index < entities.size(); ++index) {
            const auto components = entities[index]["components"];
            const auto camera = components["conjure.renderer.camera"];
            if (!camera["isMain"].as_bool()) {
                continue;
            }
            ++mainCameras;
            const auto look = components["conjure.renderer.post_process"];
            if (game == "first-person") {
                CHECK(camera["postProcess"].as_bool(true));
                CHECK(look["overridePostProcess"].as_bool());
                CHECK(look["postProcess"]["exposureCompensation"].as_f32() == 1.0f);
                CHECK(look["postProcess"]["minEv100"].as_f32() == -3.0f);
            } else {
                CHECK_FALSE(camera["postProcess"].as_bool(true));
                CHECK_FALSE(look.is_valid());
            }
        }
        CHECK(mainCameras == 1);
    }

#if defined(CONJURE_EDITOR_TEST_HAS_BINDINGS)
    TEST_CASE("starter - cameras follow between steps and R restarts the open level [dotnet][slow]"
      * doctest::timeout(900)) {
        CONJURE_TEST_REQUIRE(testing::precondition::DOTNET_RUNTIME);
        REQUIRE(editor_test::dotnet_available());
        bool firstPerson = false;
#if defined(CONJURE_WITH_PHYSICS) && CONJURE_WITH_PHYSICS
        SUBCASE("first person") {
            firstPerson = true;
        }
        SUBCASE("2D game") {}
#endif
        testing::temp_directory temporary = {};
        editor_test::headless_editor_options options = {};
        options.dotnetHost = true;
        editor_test::headless_editor editor(options);
        const auto root = temporary.path() / "Game";
        auto args = create_args(root);
        args.set("template", firstPerson ? "first-person" : "game-2d");
        args.set("starter", core::json::array({"scripts.follow-camera"}));
        (void) editor.ok("project.create", args);
        (void) editor.ok("project.open", core::json::object({{"path", root.generic_string()}, {"discard", true}}));
        editor.pump();
        REQUIRE(editor_test::pump_until(editor, [&]() { return !editor.context().imports().running(); }));
        editor.context().set_dotnet_executable("dotnet");
        REQUIRE(editor.ok("script.compile").root()["succeeded"].as_bool());
        (void) editor.ok("script.reload");
        (void) editor.ok("scene.open", core::json::object({{"path", "assets://scenes/main.scene.json"}}));

        if (firstPerson) {
            const auto player = editor.scene().guid_of(editor.scene().find_path("Player"));
            REQUIRE(player.has_value());
            const auto follow = editor.create_entity("Follow");
            const auto ref = core::json::object({{"pointer", "/Target"}, {"guid", player->to_string()}});
            (void) editor.ok("script.attach", core::json::object({
              {"entity", follow},
              {"className", "Game.Starter.FollowCamera"},
              {"fields", core::json::object({{"Target", 0}})},
              {"entityRefs", core::json::array({ref})}
            }));
        }
        constexpr std::string_view SECOND = "assets://scenes/second.scene.json";
        (void) editor.ok("scene.save_as", core::json::object({{"path", SECOND}}));
        auto &scenes = editor.context().scene_manager();
        const auto level = scenes.assets().find(SECOND);
        REQUIRE(level.has_value());
        (void) editor.ok("play.start", core::json::object({{"requireScripts", true}}));
        editor.pump(2);
        if (firstPerson) {
            // Walk far enough for two distinct poses, then sample halfway to the next fixed step.
            (void) editor.ok("input.inject", core::json::object({{"key", "W"}, {"holdFrames", 8}}));
            auto &app = editor.context().engine();
            const f64 dt = static_cast<f64>(app.time().fixedDeltaTime);
            for (int step = 0; step < 4; ++step) {
                CONJURE_REQUIRE_OK(app.step_frame(dt));
            }
            const auto player = editor.scene().find_path("Player");
            const auto &world = editor.context().world();
            const auto drawn = [&]() {
                return CONJURE_REQUIRE_NOT_NULL(world.get<scene::render_world_transform>(player)).matrix[3].z;
            };
            const f32 before = drawn();
            const auto index = app.time().fixedStepIndex;
            CONJURE_REQUIRE_OK(app.step_frame(0.5 * dt));
            REQUIRE(app.time().fixedStepIndex == index);
            const f32 between = drawn();
            const auto feet = editor.scene().local_transform_of(player);
            REQUIRE(feet.has_value());
            REQUIRE(between < before);
            REQUIRE(between > feet->position.z);
            const auto eye = editor.scene().local_transform_of(editor.scene().find_path("Camera"));
            const auto chase = editor.scene().local_transform_of(editor.scene().find_path("Follow"));
            REQUIRE(eye.has_value());
            REQUIRE(chase.has_value());
            CHECK(eye->position.z == doctest::Approx(between));
            CHECK(chase->position.z == doctest::Approx(between + 6.0f));
        }
        (void) editor.ok("input.inject", core::json::object({{"key", "R"}}));
        editor.pump();
        CHECK(scenes.is_load_pending(*level));
        (void) editor.ok("play.stop");

        // Without a file, the same key should leave this player here and the script running.
        (void) editor.ok("scene.new", core::json::object({{"name", "Untitled"}, {"discard", true}}));
        const auto owner = editor.create_entity("Player");
        if (firstPerson) {
            (void) editor.ok("component.add", core::json::object({
              {"entity", owner}, {"type", "character_controller"}
            }));
        }
        (void) editor.ok("script.attach", core::json::object({
          {"entity", owner}, {"className", firstPerson ? "Game.Starter.ClimbSteps" : "Game.Starter.CollectStars"}
        }));
        (void) editor.ok("play.start", core::json::object({{"requireScripts", true}}));
        editor.pump();
        (void) editor.ok("input.inject", core::json::object({{"key", "R"}}));
        editor.pump(2);
        CHECK(editor.log().contains(core::log_level::WARN, "Save the scene"));
        CHECK(scenes.loaded_scenes().empty());
        (void) editor.ok("play.stop");
    }
#endif
#endif
#endif
}
