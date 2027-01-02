#include "conjure/testing/doctest.h"
#include "conjure/testing/folder_link.h"
#include "conjure/testing/temp_directory.h"

#include "editor_test_support.h"

#include "editor/core/asset_move_files.h"
#include "editor/core/scene_autosave.h"

#include "conjure/editor/command_dispatcher.h"
#include "conjure/editor/editor_application.h"
#include "conjure/editor/editor_context.h"
#include "conjure/editor/editor_error.h"
#include "conjure/editor/protocol/protocol_message.h"
#include "conjure/editor/undo_stack.h"

#include "conjure/assets/asset_database.h"
#include "conjure/assets/asset_importer.h"
#include "conjure/assets/asset_meta.h"
#include "conjure/assets/asset_type_registry.h"
#include "conjure/core/executable_path.h"
#include "conjure/core/json/document.h"
#include "conjure/core/platform_detect.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/uuid.h"
#include "conjure/core/vfs/memory_file_system.h"
#include "conjure/core/vfs/native_file_system.h"
#include "conjure/engine/engine_context.h"
#include "conjure/engine/project.h"
#include "conjure/renderer/renderer.h"
#include "conjure/scene/prefab_nested.h"
#include "conjure/ui/register.h"
#include "conjure/ui/ui_document.h"
#include "conjure/ui/ui_registry.h"

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    #include "conjure/scripting/script_class_registry.h"
    #include "conjure/scripting/script_runtime.h"
#endif

#include <algorithm>
#include <filesystem>
#include <format>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

using namespace conjure;
using namespace conjure::editor;

namespace {

    constexpr std::string_view SKY = "assets://box/sky.png";
    constexpr std::string_view KEEPER = "assets://keeper.prefab.json";

    // The importer reads only the images that a texture uses.
    constexpr std::string_view TREE =
      R"({"asset":{"version":"2.0"},"images":[{"uri":"box/sky.png"}],"textures":[{"source":0}]})";

    [[nodiscard]] std::vector<std::string> texts(const core::json::value &list) {
        std::vector<std::string> found = {};
        for (const auto item : list) {
            found.emplace_back(item.as_string());
        }
        return found;
    }

    struct resolution_fixture {
        editor_test::headless_editor editor = {};
        std::filesystem::path assets = editor.project_directory() / "assets";
        std::string sky = texture("box/sky.png");
        std::string sprite = editor.create_entity("Sky");

        resolution_fixture() {
            show(sprite, sky);
        }

        void show(const std::string &entity, const std::string &id) {
            (void) editor.ok("component.add", core::json::object({
              {"entity", entity}, {"type", "sprite"}, {"value", core::json::object({{"texture", id}})}
            }));
        }

        std::string texture(const std::string &name) {
            (void) editor_test::write_tiny_png(assets / name);
            const auto result = editor.ok("asset.import", core::json::object({{"source", name}}));
            return std::string(result.root()["uuid"].as_string());
        }

        [[nodiscard]] std::string current() {
            const auto value = editor.ok("component.get", core::json::object({
              {"entity", sprite}, {"path", "sprite.texture"}
            }));
            return std::string(value.root()["value"].as_string());
        }

        [[nodiscard]] core::json::document ask(
          std::string_view how, std::string_view to = {}, bool folder = false
        ) {
            auto args = folder ? core::json::object({{"path", "assets://box"}}) :
              core::json::object({{"asset", sky}});
            auto choices = core::json::document::array();
            if (!how.empty()) {
                choices.push_back(core::json::object({{"asset", sky}, {"action", how}, {"to", to}}));
            }
            args.set("resolutions", choices);
            args.set("dryRun", true);
            return args;
        }

        // Clears the sky in a folder where another picture stays.
        [[nodiscard]] core::json::document keep_another() {
            const auto other = texture("box/other.png");
            show(editor.create_entity("Other"), other);
            auto args = ask("clear", "", true);
            args.set("resolutions", core::json::array({
              core::json::object({{"asset", sky}, {"action", "clear"}}),
              core::json::object({{"asset", other}, {"action", "keep"}})
            }));
            return args;
        }

        [[nodiscard]] core::json::document confirm(core::json::document request) {
            const auto result = editor.ok(
              request.root().contains("path") ? "asset.delete_folder" : "asset.delete", request
            );
            request.set("expected", result.root()["expected"]);
            request.set("dryRun", false);
            return request;
        }

        // A prefab whose file names an asset in a script of a class that nobody knows. What the list is for can't be
        // told, so that place can't be cleared.
        [[nodiscard]] std::filesystem::path keeper(const std::string &named) {
            (void) editor.ok("prefab.create", core::json::object({
              {"entity", editor.create_entity("Keeper")}, {"path", "keeper"}
            }));
            const auto file = assets / "keeper.prefab.json";
            auto saved = core::json::document::parse_file(file);
            CONJURE_REQUIRE_OK(saved);
            const auto script = core::json::object({
              {"class", "Game.Unavailable"}, {"fields", core::json::object({{"values", core::json::array({named})}})}
            });
            REQUIRE(saved.value().set_pointer(
              editor_test::components_pointer(saved.value().root(), 0) + "conjure.scripting.script_component",
              core::json::object({{"scripts", core::json::array({script})}})
            ));
            CONJURE_REQUIRE_OK(saved.value().write_file(file, true));
            return file;
        }

        // Another asset that names the sky, in place of the sprite, which has it no more.
        void only_user(std::string_view name, std::string_view source) {
            (void) editor.ok("component.remove", core::json::object({{"entity", sprite}, {"type", "sprite"}}));
            editor_test::write_file_with_folders(assets / name, source);
            (void) editor.ok("asset.import", core::json::object({{"source", name}}));
        }

        [[nodiscard]] std::string material() const {
            return "{\"textures\":{\"baseColour\":\"" + sky + "\"}}";
        }
    };

    void delete_stored_widget(std::string_view child, std::string_view members = {}) {
        editor_test::headless_editor editor = {};
        const auto files = editor.project_directory() / "assets/ui";
        constexpr std::string_view HUD = "assets://ui/hud.ui.json";
        constexpr std::string_view SLOT = "assets://ui/slot.ui.json";
        constexpr std::string_view OTHER = "assets://ui/other.ui.json";
        (void) editor.ok("ui.create", core::json::object({{"path", HUD}, {"kind", "SCREEN"}}));
        const auto widget = [&](const std::string &name) {
            editor_test::write_file_with_folders(files / name,
              R"({"format":"conjure.ui","version":1,"kind":"WIDGET","nextNodeId":2,"nextMemberId":1,)"
              R"("contract":{"name":"Slot"},"root":{"id":1,"type":"panel"}})");
            const auto result = editor.ok("asset.import", core::json::object({{"source", "ui/" + name}}));
            return std::string(result.root()["uuid"].as_string());
        };
        const auto slot = widget("slot.ui.json");
        const auto other = widget("other.ui.json");
        // These forms can be saved before they can be played. Parse their source, without cooking it.
        const auto path = files / "hud.ui.json";
        const auto source = std::format(
          R"({{"format":"conjure.ui","version":1,"kind":"SCREEN","nextNodeId":3,"nextMemberId":1,)"
          R"("contract":{{"name":"Hud"}},"root":{{"id":1,"type":"panel","children":[{{"id":2,{}}}]}}{}}})",
          child, members
        );
        editor_test::write_file_with_folders(path, source);
        const auto check = [&](std::string_view wanted) {
            const auto text = editor_test::read_text_file(path);
            std::vector<std::string> required = {};
            const auto sites = conjure::ui::document_asset_pointers(
              text, HUD, {}, {}, [&](std::string_view pointer) { required.emplace_back(pointer); }
            );
            CONJURE_REQUIRE_OK(sites);
            REQUIRE_FALSE(sites.value().empty());
            CHECK(required == sites.value());
            const auto json = core::json::document::parse(text);
            CONJURE_REQUIRE_OK(json);
            for (const auto &pointer : sites.value()) {
                CHECK(json.value().root().at_pointer(pointer).as_string() == wanted);
            }
        };
        check(SLOT);
        const auto request = [&](std::string_view action) {
            auto args = core::json::object({{"asset", slot}, {"dryRun", true}});
            auto choices = core::json::document::array();
            if (!action.empty()) {
                choices.push_back(core::json::object({
                  {"asset", slot}, {"action", action}, {"to", action == "replace" ? other : ""}
                }));
            }
            args.set("resolutions", choices);
            return args;
        };
        const auto preview = editor.ok("asset.delete", request(""));
        const auto rows = preview.root()["referenceRows"];
        REQUIRE(rows.size() == 1);
        const auto reason = rows[0]["reason"].as_string();
        REQUIRE(reason.find("widget") != std::string_view::npos);
        CHECK(rows[0]["canReplace"].as_bool());
        const auto refused = editor.send("asset.delete", request("clear"));
        CHECK_FALSE(refused.ok);
        CHECK(refused.errorMessage.find(reason) != std::string::npos);
        CHECK(editor_test::read_text_file(path) == source);
        CHECK(std::filesystem::exists(files / "slot.ui.json"));
        check(SLOT);
        auto args = request("replace");
        const auto replace = editor.ok("asset.delete", args);
        args.set("expected", replace.root()["expected"]);
        args.set("dryRun", false);
        (void) editor.ok("asset.delete", args);
        CHECK_FALSE(std::filesystem::exists(files / "slot.ui.json"));
        check(OTHER);
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(path) == source);
        check(SLOT);
        (void) editor.ok("history.redo");
        check(OTHER);
    }

    /// <summary>
    /// Puts another asset database in the editor's place for its lifetime, also when a REQUIRE ends the case early.
    /// </summary>
    class database_scope {
        private:
            engine::engine_context &mEngine;
            assets::asset_database *mPrevious = nullptr;

        public:
            database_scope(engine::engine_context &engine, assets::asset_database &database) :
              mEngine(engine),
              mPrevious(engine.assetDatabase) {
                engine.assetDatabase = &database;
            }

            ~database_scope() {
                mEngine.assetDatabase = mPrevious;
            }

            database_scope(const database_scope &) = delete;
            database_scope &operator=(const database_scope &) = delete;
    };

    void resolve_inherited_asset(bool font, bool replace) {
        editor_test::headless_editor editor = {};
        const auto folder = editor.project_directory() / "assets/ui";
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const auto install = [&](const std::string &file) {
            (void) editor.ok("asset.import", core::json::object({{"source", "ui/" + file}}));
            return database.find_by_path("assets://ui/" + file);
        };
        const std::string old = font ? "Old.font.json" : "Old.png";
        const std::string next = font ? "New.font.json" : "New.png";
        if (font) {
            for (const auto &name : {old, next}) {
                editor_test::write_file_with_folders(folder / name,
                  R"({"format":"conjure.font","version":1,"faces":{"regular":"face.ttf"},)"
                  R"("render":{"mode":"DYNAMIC"}})");
            }
            std::error_code error = {};
            std::filesystem::copy_file(
              core::executable_directory() / "engine/fonts/inter/Inter-Regular.ttf", folder / "face.ttf", error
            );
            REQUIRE_FALSE(error);
        } else {
            (void) editor_test::write_tiny_png(folder / old);
            (void) editor_test::write_tiny_png(folder / next);
        }
        const auto target = install(old);
        const auto other = install(next);
        REQUIRE(target.has_value());
        REQUIRE(other.has_value());
        const auto document = [&](std::string_view value) {
            return std::format(
              R"({{"format":"conjure.ui","version":1,"kind":"WIDGET","nextNodeId":2,"nextMemberId":1,)"
              R"("contract":{{"name":"Row"}},"root":{{"id":1,"type":"{}","{}":"{}"}}}})",
              font ? "label" : "image", font ? "font" : "image", value
            );
        };
        const auto base = document("assets://ui/" + old);
        const std::string derived = R"({
          "format":"conjure.ui","version":1,"kind":"WIDGET","extends":"assets://ui/row.ui.json",
          "nextNodeId":1,"nextMemberId":1,"contract":{"name":"FancyRow"}
        })";
        editor_test::write_file_with_folders(folder / "row.ui.json", base);
        const auto parent = install("row.ui.json");
        editor_test::write_file_with_folders(folder / "fancy.ui.json", derived);
        const auto child = install("fancy.ui.json");
        REQUIRE(parent.has_value());
        REQUIRE(child.has_value());
        auto args = core::json::object({
          {"asset", target->to_string()}, {"dryRun", true},
          {"resolutions", core::json::array({core::json::object({
            {"asset", target->to_string()}, {"action", replace ? "replace" : "clear"},
            {"to", replace ? other->to_string() : ""}
          })})}
        });
        // A base that can no longer be read but still names the asset stops every change.
        editor_test::write_file_with_folders(folder / "row.ui.json", base.substr(0, base.size() - 1));
        CHECK_FALSE(editor.send("asset.delete", args).ok);
        CHECK(editor_test::read_text_file(folder / "fancy.ui.json") == derived);
        editor_test::write_file_with_folders(folder / "row.ui.json", base);
        const auto preview = editor.ok("asset.delete", args);
        const auto rows = preview.root()["referenceRows"];
        REQUIRE(rows.size() == 1);
        CHECK(rows[0]["canReplace"].as_bool());
        CHECK(rows[0]["reason"].as_string().empty());
        REQUIRE(rows[0]["users"].size() == 2);
        CHECK(rows[0]["users"][0].as_string() == "assets://ui/fancy.ui.json");
        CHECK(rows[0]["users"][1].as_string() == "assets://ui/row.ui.json");
        args.set("dryRun", false);
        args.set("expected", preview.root()["expected"]);
        (void) editor.ok("asset.delete", args);
        const auto check = [&](bool undo) {
            CHECK(editor_test::read_text_file(folder / "fancy.ui.json") == derived);
            const auto text = editor_test::read_text_file(folder / "row.ui.json");
            const auto source = core::json::document::parse(text);
            CONJURE_REQUIRE_OK(source);
            const auto value = undo ? "assets://ui/" + old : replace ? "assets://ui/" + next : "";
            CHECK(source.value().root()["root"][font ? "font" : "image"].as_string() == value);
            CHECK(database.is_stale(*parent));
            CHECK(database.is_stale(*child));
            auto &jobs = CONJURE_REQUIRE_NOT_NULL(editor.context().engine_context().jobs);
            CONJURE_REQUIRE_OK(database.import_stale(jobs));
            for (const auto &id : {*parent, *child}) {
                CHECK(database.status_of(id) == assets::asset_record_status::OK);
                const auto uses = database.dependencies_of(id);
                const auto depends = [&](const core::uuid &asset) {
                    return std::ranges::any_of(uses, [&](const core::uuid &use) { return use == asset; });
                };
                CHECK(depends(*target) == undo);
                CHECK(depends(*other) == (!undo && replace));
            }
        };
        check(false);
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(folder / "row.ui.json") == base);
        check(true);
        (void) editor.ok("history.redo");
        check(false);
    }
}

TEST_SUITE("editor/asset_resolution") {

    TEST_CASE("asset.delete - a nested widget must be replaced or kept") {
        delete_stored_widget(R"("use":"assets://ui/slot.ui.json")");
    }

    TEST_CASE("asset.delete - a spawn list must keep a widget path") {
        delete_stored_widget(R"("type":"panel")", R"(,"spawns":["assets://ui/slot.ui.json"])");
    }

    TEST_CASE("asset.delete - a repeat template must keep a widget path") {
        delete_stored_widget(
          R"("type":"wrap","repeat":{"source":"input.prompts","key":"Action","template":"assets://ui/slot.ui.json"})"
        );
    }

    TEST_CASE("asset.delete - a drag preview and its spawn list follow the same replacement") {
        delete_stored_widget(
          R"("type":"panel","dragSource":{"type":"Item","preview":{"use":"assets://ui/slot.ui.json"}})",
          R"(,"spawns":["assets://ui/slot.ui.json"])"
        );
    }

    TEST_CASE("asset.delete - a spawn action and its spawn list follow the same replacement") {
        delete_stored_widget(
          R"("type":"button")",
          R"(,"spawns":["assets://ui/slot.ui.json"],"routes":[{"node":2,"on":"clicked",)"
          R"("do":[{"do":"spawn","use":"assets://ui/slot.ui.json","into":1}]}])"
        );
    }

    TEST_CASE("asset.delete - a picture inherited from a read-only base cannot be cleared or replaced") {
        // A project's widget extends one of its own mount or of engine:// (docs/design/19_ui_system.md, "Mount").
        core::vfs::memory_file_system library = {};
        editor_test::headless_editor editor = {};
        const auto folder = editor.project_directory() / "assets/ui";
        const auto install = [&](const std::string &name) {
            (void) editor_test::write_tiny_png(folder / name);
            const auto image = editor.ok("asset.import", core::json::object({{"source", "ui/" + name}}));
            return std::string(image.root()["uuid"].as_string());
        };
        const auto target = install("Old.png");
        const auto other = install("New.png");
        constexpr std::string_view SCREEN = "assets://ui/child.ui.json";
        (void) editor.ok("ui.create", core::json::object({{"path", SCREEN}, {"kind", "SCREEN"}}));
        constexpr std::string_view BASE =
          R"({"format":"conjure.ui","version":1,"kind":"WIDGET","nextNodeId":2,"nextMemberId":1,)"
          R"("contract":{"name":"Row"},"root":{"id":1,"type":"image","image":"assets://ui/Old.png"}})";
        CONJURE_REQUIRE_OK(library.write_file("row.ui.json", std::as_bytes(std::span(BASE))));
        assets::asset_meta meta = {};
        meta.id = assets::asset_id::generate();
        meta.importerId = std::string(conjure::ui::UI_DOCUMENT_IMPORTER_ID);
        CONJURE_REQUIRE_OK(assets::write_asset_meta(library, "row.ui.json.meta", meta));
        // The project's files again, with this library in the place of the one beside the editor.
        auto &engine = editor.context().engine_context();
        assets::asset_type_registry types = {};
        assets::importer_registry importers = {};
        CONJURE_REQUIRE_OK(renderer::renderer::register_asset_types(types, importers));
        CONJURE_REQUIRE_OK(conjure::ui::register_asset_types(types, importers));
        assets::asset_database database(CONJURE_REQUIRE_NOT_NULL(engine.assetDatabase).vfs(), importers, types);
        CONJURE_REQUIRE_OK(database.add_mount("assets", "assets"));
        CONJURE_REQUIRE_OK(database.add_mount("engine", "", library, true));
        CONJURE_REQUIRE_OK(database.open(".conjure/test-cache", "test"));
        CONJURE_REQUIRE_OK(database.scan());
        CONJURE_REQUIRE_OK(database.import_stale(CONJURE_REQUIRE_NOT_NULL(engine.jobs)));
        const database_scope scope(engine, database);
        // Leave the importer without a cached edge. The inherited site alone must stop the edit.
        constexpr std::string_view CHILD =
          R"({"format":"conjure.ui","version":1,"kind":"WIDGET","extends":"engine://row.ui.json",)"
          R"("nextNodeId":1,"nextMemberId":1,"contract":{"name":"FancyRow"}})";
        editor_test::write_file_with_folders(folder / "child.ui.json", CHILD);
        auto args = core::json::object({{"asset", target}, {"dryRun", true}});
        args.set("resolutions", core::json::document::array());
        const auto preview = editor.ok("asset.delete", args);
        const auto rows = preview.root()["referenceRows"];
        REQUIRE(rows.size() == 1);
        CHECK(rows[0]["reason"].as_string() == "Another source file needs this file.");
        CHECK_FALSE(rows[0]["canReplace"].as_bool());
        REQUIRE(rows[0]["users"].size() == 1);
        CHECK(rows[0]["users"][0].as_string() == SCREEN);
        for (const std::string_view action : {"clear", "replace"}) {
            args.set("resolutions", core::json::array({core::json::object({
              {"asset", target}, {"action", action}, {"to", action == "replace" ? other : ""}
            })}));
            const auto refused = editor.send("asset.delete", args);
            CHECK_FALSE(refused.ok);
            CHECK(refused.errorMessage.find("Another source file needs this file.") != std::string::npos);
        }
        CHECK(std::filesystem::exists(folder / "Old.png"));
        CHECK(editor_test::read_text_file(folder / "child.ui.json") == CHILD);
        const auto unchanged = library.read_text_file("row.ui.json");
        CONJURE_REQUIRE_OK(unchanged);
        CHECK(unchanged.value() == BASE);
    }

    TEST_CASE("asset.delete - an inherited picture changes only at its base and both widgets reimport") {
        SUBCASE("Replace") {
            resolve_inherited_asset(false, true);
        }
        SUBCASE("None") {
            resolve_inherited_asset(false, false);
        }
    }

    TEST_CASE("asset.delete - an inherited font changes only at its base and both widgets reimport") {
        SUBCASE("Replace") {
            resolve_inherited_asset(true, true);
        }
        SUBCASE("None") {
            resolve_inherited_asset(true, false);
        }
    }

    TEST_CASE("asset.delete - a broken document matters only to the id or path in its current text") {
        resolution_fixture test;
        std::string owner = "paint.cmat";
        bool model = false;
        SUBCASE("a material names the id") {}
        SUBCASE("a model names the path") {
            model = true;
            owner = "tree.gltf";
        }
        test.only_user(owner, model ? std::string(TREE) : test.material());
        const auto old = test.sky;
        test.sky = test.texture("box/sea.png");
        const auto other = test.texture("box/land.png");
        const auto file = test.assets / owner;
        const auto before = test.confirm(test.ask(""));
        const auto broken = model ? std::string(R"({"images":[{"uri":"box/sea.png")") :
          std::string(R"({"textures":{"normal":")") + test.sky;
        editor_test::write_file_with_folders(file, broken);
        const auto preview = test.editor.ok("asset.delete", test.ask(""));
        const auto rows = preview.root()["referenceRows"];
        REQUIRE(rows.size() == 1);
        CHECK(texts(rows[0]["users"]) == std::vector<std::string>{"assets://" + owner});
        CHECK(rows[0]["reason"].as_string().find("may use it") != std::string_view::npos);
        CHECK(rows[0]["reason"].as_string().find(owner) != std::string_view::npos);
        CHECK(rows[0]["skipped"].size() == 1);
        CHECK_FALSE(rows[0]["canReplace"].as_bool(true));
        CHECK_FALSE(test.editor.send("asset.delete", test.ask("replace", other)).ok);
        CHECK_FALSE(test.editor.send("asset.delete", before).ok);
        CHECK(editor_test::read_text_file(file) == broken);
        CHECK(std::filesystem::exists(test.assets / "box/sea.png"));

        // Stale importer dependencies must not turn an unrelated deletion into another question.
        test.sky = old;
        CHECK(test.editor.ok("asset.delete", test.ask("")).root()["referenceRows"].size() == 0);
    }

    TEST_CASE("asset.delete - a document that cannot open is skipped by name with the reason") {
        resolution_fixture test;
        test.only_user("paint.cmat", test.material());
        test.sky = test.texture("sea.png");
        const auto file = test.assets / "paint.cmat";
        std::error_code error = {};
        REQUIRE(std::filesystem::remove(file, error));
        REQUIRE(std::filesystem::create_directory(file, error));
        const auto preview = test.editor.ok("asset.delete", test.ask(""));
        const auto rows = preview.root()["referenceRows"];
        REQUIRE(rows.size() == 1);
        CHECK(rows[0]["skipped"].size() == 1);
        CHECK(rows[0]["reason"].as_string().find("Skipped 'assets://paint.cmat'") != std::string_view::npos);
        CHECK(rows[0]["reason"].as_string().find("changed outside Conjure") != std::string_view::npos);
        CHECK_FALSE(rows[0]["canReplace"].as_bool(true));
        CHECK_FALSE(test.editor.send("asset.delete", test.ask("clear")).ok);
        CHECK(std::filesystem::is_directory(file));
        REQUIRE(std::filesystem::remove(file, error));
        CHECK(test.editor.ok("asset.delete", test.ask("")).root()["referenceRows"].size() == 0);
    }

    TEST_CASE("asset.delete - only an explicit choice for each direct user enables removal") {
        resolution_fixture test;
        const auto revision = test.editor.context().revision();
        const auto preview = test.editor.ok("asset.delete", test.ask(""));
        CHECK(test.editor.context().revision() == revision);
        CHECK_FALSE(preview.root()["referenceRevision"].as_string().empty());
        const auto row = preview.root()["referenceRows"][0];
        CHECK(row["asset"].as_string() == test.sky);
        CHECK(row["users"].size() == 1);
        CHECK(row["action"].as_string().empty());
        CHECK_FALSE(preview.root()["ready"].as_bool());
        CHECK_FALSE(test.editor.send("asset.delete", test.confirm(test.ask(""))).ok);
        CHECK_FALSE(test.editor.send("asset.delete", test.ask("replace", test.sky)).ok);
        CHECK_FALSE(test.editor.send("asset.delete", test.ask("keep")).ok);
        CHECK(std::filesystem::is_regular_file(test.assets / "box/sky.png"));
    }

    TEST_CASE("asset.delete_folder - a kept or moved file never counts as a deletion") {
        resolution_fixture test;
        const auto plain = test.assets / "box" / "extra.txt";
        editor_test::write_file_with_folders(plain, "extra");
        const auto kept = test.editor.ok("asset.delete_folder", test.ask("keep", "", true));
        CHECK(kept.root()["deleteCount"].as_u64() == 1);
        CHECK_FALSE(kept.root()["ready"].as_bool());
        REQUIRE(std::filesystem::remove(plain));
        const auto none = test.editor.ok("asset.delete_folder", test.ask("keep", "", true));
        CHECK_FALSE(none.root()["ready"].as_bool());
        const auto move = test.editor.ok("asset.delete_folder", test.ask("move", "assets://", true));
        CHECK(move.root()["deleteCount"].as_u64() == 0);
        CHECK(move.root()["moveCount"].as_u64() == 1);
        CHECK(move.root()["ready"].as_bool());
        CHECK_FALSE(test.editor.send("asset.delete_folder", test.ask("move", "assets://box", true)).ok);
        CHECK(std::filesystem::is_regular_file(test.assets / "box/sky.png"));
    }

    TEST_CASE("asset.delete - replacement patches live and prefab slots with exact repeatable Undo") {
        resolution_fixture test;
        auto &editor = test.editor;
        const auto stone = test.texture("stone.png");
        (void) editor.ok("prefab.create", core::json::object({{"entity", test.sprite}, {"path", "sky"}}));
        const auto file = test.assets / "sky.prefab.json";
        const auto original = editor_test::read_text_file(file);
        REQUIRE(original.find(test.sky) != std::string::npos);
        const auto before = editor.context().undo().cursor();
        (void) editor.ok("asset.delete", test.confirm(test.ask("replace", stone)));
        CHECK(editor.context().undo().cursor() == before + 1);
        for (int pass = 0; pass < 2; ++pass) {
            CHECK(test.current() == stone);
            CHECK(editor_test::read_text_file(file).find(stone) != std::string::npos);
            CHECK_FALSE(std::filesystem::exists(test.assets / "box/sky.png"));
            (void) editor.ok("history.undo");
            CHECK(test.current() == test.sky);
            CHECK(editor_test::read_text_file(file) == original);
            CHECK(std::filesystem::exists(test.assets / "box/sky.png.meta"));
            (void) editor.ok("history.redo");
        }
        CHECK(test.current() == stone);
        editor_test::write_file_with_folders(file, original + " ");
        CHECK_FALSE(editor.send("history.undo").ok);
        CHECK(editor_test::read_text_file(file) == original + " ");
        CHECK(test.current() == stone);
    }

    TEST_CASE("asset.delete - replacing references locally splits an open client group") {
        resolution_fixture test;
        auto &editor = test.editor;
        const auto stone = test.texture("stone.png");
        protocol_request request = {};
        request.command = "asset.delete";
        request.args = test.confirm(test.ask("replace", stone));
        (void) editor.ok("editor.begin_transaction", core::json::object({{"label", "Changes"}}));
        REQUIRE(editor.context().dispatcher().dispatch(request)->ok);
        CHECK(test.current() == stone);
        CHECK_FALSE(editor.context().undo().has_open_transaction());
        (void) editor.ok("editor.end_transaction");
        (void) editor.ok("history.undo");
        CHECK(test.current() == test.sky);
    }

    TEST_CASE("asset.delete - Undo and Redo still work once the open scene was saved") {
        resolution_fixture test;
        auto &editor = test.editor;
        const auto stone = test.texture("stone.png");
        (void) editor.ok("scene.save");
        (void) editor.ok("asset.delete", test.confirm(test.ask("replace", stone)));
        // Saved with a later change in it, the file is no longer the one the deletion wrote.
        (void) editor.create_entity("Later");
        (void) editor.ok("scene.save");
        const auto name = std::string(editor.context().scene_path().substr(std::string_view("assets://").size()));
        const auto scene = test.assets / name;
        REQUIRE(editor_test::read_text_file(scene).find(stone) != std::string::npos);
        for (int pass = 0; pass < 2; ++pass) {
            (void) editor.ok("history.undo");
            (void) editor.ok("history.undo");
            CHECK(test.current() == test.sky);
            CHECK(std::filesystem::exists(test.assets / "box/sky.png"));
            // The saved file still has the replacement, so the scene has something to save.
            CHECK(editor.context().scene_dirty());
            CHECK(editor_test::read_text_file(scene).find(stone) != std::string::npos);
            (void) editor.ok("scene.save");
            CHECK(editor_test::read_text_file(scene).find(test.sky) != std::string::npos);
            (void) editor.ok("history.redo");
            CHECK(test.current() == stone);
            CHECK_FALSE(std::filesystem::exists(test.assets / "box/sky.png"));
            (void) editor.ok("history.redo");
            CHECK(editor.context().scene_dirty());
            (void) editor.ok("scene.save");
            CHECK(editor_test::read_text_file(scene).find(stone) != std::string::npos);
        }
    }

    TEST_CASE("asset.delete - a recovered scene can still be saved to the file that the deletion rewrote") {
        resolution_fixture test;
        auto &editor = test.editor;
        auto &context = editor.context();
        const auto stone = test.texture("stone.png");
        (void) editor.ok("scene.save");
        const std::string path(editor_test::TEST_SCENE);
        const auto file = test.assets / path.substr(std::string_view("assets://").size());
        // What a crash leaves: a copy with unsaved work that nobody holds.
        scene_autosave::begin(context);
        (void) editor.create_entity("Unsaved");
        CONJURE_REQUIRE_NOT_NULL(scene_autosave::get(context)).tick(context, true);
        (void) scene_autosave::detach(context);
        (void) editor.ok("scene.open", core::json::object({{"path", path}, {"discard", true}}));
        scene_autosave::begin(context);
        CONJURE_REQUIRE_OK(CONJURE_REQUIRE_NOT_NULL(scene_autosave::get(context)).open_copy(context));
        REQUIRE(context.scene_path() == path);
        (void) editor.ok("asset.delete", test.confirm(test.ask("replace", stone)));
        REQUIRE(editor_test::read_text_file(file).find(stone) != std::string::npos);
        std::string_view used = stone;
        SUBCASE("after the deletion") {}
        SUBCASE("after its Undo") {
            (void) editor.ok("history.undo");
            used = test.sky;
        }
        (void) editor.ok("scene.save");
        CHECK(context.scene_path() == path);
        const auto saved = editor_test::read_text_file(file);
        CHECK(saved.find(used) != std::string::npos);
        CHECK(saved.find("Unsaved") != std::string::npos);
    }

    TEST_CASE("asset.delete - Redo does not need the undone scene as the deletion found it") {
        resolution_fixture test;
        auto &editor = test.editor;
        bool saves = false;
        SUBCASE("the deletion and a later change were saved, and nothing after Undo") {
            (void) editor.ok("scene.save");
            (void) editor.ok("asset.delete", test.confirm(test.ask("clear")));
            (void) editor.create_entity("Later");
            (void) editor.ok("scene.save");
            (void) editor.ok("history.undo");
        }
        SUBCASE("the reference was saved only after Undo") {
            (void) editor.ok("asset.delete", test.confirm(test.ask("clear")));
            saves = true;
        }
        for (int pass = 0; pass < 2; ++pass) {
            (void) editor.ok("history.undo");
            CHECK(test.current() == test.sky);
            CHECK(std::filesystem::exists(test.assets / "box/sky.png"));
            if (saves) {
                (void) editor.ok("scene.save");
            }
            (void) editor.ok("history.redo");
            CHECK(test.current().empty());
            CHECK_FALSE(std::filesystem::exists(test.assets / "box/sky.png"));
            CHECK(editor.context().scene_dirty());
        }
    }

    TEST_CASE("asset.delete - a first save or a save under another name keeps the deletion in Undo and Redo") {
        resolution_fixture test;
        auto &editor = test.editor;
        bool changesLater = false;
        SUBCASE("the scene had no file") {
            (void) editor.ok("scene.new", core::json::object({{"name", "fresh"}, {"discard", true}}));
            REQUIRE(editor.context().scene_path().empty());
            test.sprite = editor.create_entity("Sky");
            test.show(test.sprite, test.sky);
        }
        SUBCASE("the scene was saved with the reference") {
            (void) editor.ok("scene.save");
        }
        SUBCASE("the reference was never saved") {
            REQUIRE(editor.context().scene_dirty());
        }
        SUBCASE("the scene changed after the deletion and was saved again") {
            changesLater = true;
            (void) editor.ok("scene.save");
        }
        const auto earlier = test.assets / "scenes/test.scene.json";
        const auto before = std::filesystem::exists(earlier) ? editor_test::read_text_file(earlier) : std::string{};
        (void) editor.ok("asset.delete", test.confirm(test.ask("clear")));
        if (changesLater) {
            (void) editor.create_entity("Later");
            (void) editor.ok("scene.save");
        }
        const auto cleared = before.empty() ? std::string{} : editor_test::read_text_file(earlier);
        (void) editor.ok("scene.save_as", core::json::object({{"path", "scenes/other"}}));
        const auto scene = test.assets / "scenes/other.scene.json";
        CHECK(editor_test::read_text_file(scene).find(test.sky) == std::string::npos);
        if (changesLater) {
            REQUIRE(cleared.find("Later") != std::string::npos);
            (void) editor.ok("history.undo");
            REQUIRE(test.current().empty());
        }
        // A version of the earlier file that somebody saved is not the deletion's to change.
        const auto &restored = changesLater ? cleared : before;
        for (int pass = 0; pass < 3; ++pass) {
            // The second pass saves the scene with the deletion undone: from then on, this is the saved step. Until
            // then it's the last one before Save As.
            (void) editor.ok("history.undo");
            CHECK(test.current() == test.sky);
            CHECK(std::filesystem::exists(test.assets / "box/sky.png"));
            CHECK(editor.context().scene_dirty() == (pass != 2));
            if (!before.empty()) {
                CHECK(editor_test::read_text_file(earlier) == restored);
            }
            if (pass == 1) {
                (void) editor.ok("scene.save");
                CHECK(editor_test::read_text_file(scene).find(test.sky) != std::string::npos);
            }
            (void) editor.ok("history.redo");
            CHECK(test.current().empty());
            CHECK_FALSE(std::filesystem::exists(test.assets / "box/sky.png"));
            CHECK(editor.context().scene_dirty() == (pass != 0 || changesLater));
            if (!before.empty()) {
                CHECK(editor_test::read_text_file(earlier) == cleared);
            }
        }
    }

    TEST_CASE("asset.delete - a late user or changed source invalidates the preview") {
        resolution_fixture test;
        const auto earlier = test.confirm(test.ask("clear"));
        const auto other = test.editor.create_entity("Late");
        (void) test.editor.ok("component.add", core::json::object({
          {"entity", other}, {"type", "sprite"}, {"value", core::json::object({{"texture", test.sky}})}
        }));
        CHECK_FALSE(test.editor.send("asset.delete", earlier).ok);
        const auto next = test.confirm(test.ask("clear"));
        editor_test::write_file_with_folders(test.assets / "box/sky.png", "changed");
        CHECK_FALSE(test.editor.send("asset.delete", next).ok);
        CHECK(test.current() == test.sky);
        CHECK(editor_test::read_text_file(test.assets / "box/sky.png") == "changed");
    }

    TEST_CASE("asset.delete - permanent consent covers clearing references when Undo cannot fit") {
        resolution_fixture test;
        auto &editor = test.editor;
        editor.context().undo().set_size_limit(8);
        const auto args = test.confirm(test.ask("clear"));
        CHECK(editor.fail("asset.delete", args) == protocol_error_code::UNDO_TOO_LARGE);
        CHECK(test.current() == test.sky);
        CHECK(std::filesystem::exists(test.assets / "box/sky.png"));

        protocol_request request = {};
        request.id = make_id(1);
        request.command = "asset.delete";
        request.args = args;
        request.clientId = editor.client_id();
        request.allowUnrecorded = true;
        const auto response = editor.context().dispatcher().dispatch(request);
        REQUIRE(response.has_value());
        REQUIRE(response->ok);
        CHECK(test.current().empty());
        CHECK_FALSE(std::filesystem::exists(test.assets / "box/sky.png"));
        CHECK(editor.context().undo().size() == 0);
    }

    TEST_CASE("asset.delete_folder - move one file out while removing the rest in one step") {
        resolution_fixture test;
        const auto plain = test.assets / "box/extra.txt";
        editor_test::write_file_with_folders(plain, "inside");
        const auto request = test.confirm(test.ask("move", "assets://", true));
        (void) test.editor.ok("asset.delete_folder", request);
        CHECK_FALSE(std::filesystem::exists(test.assets / "box"));
        CHECK(std::filesystem::exists(test.assets / "sky.png.meta"));
        CHECK(test.current() == test.sky);
        (void) test.editor.ok("history.undo");
        CHECK(editor_test::read_text_file(plain) == "inside");
        CHECK(std::filesystem::exists(test.assets / "box/sky.png"));
        editor_test::write_file_with_folders(plain, "outside");
        CHECK_FALSE(test.editor.send("history.redo").ok);
        CHECK(editor_test::read_text_file(plain) == "outside");
        editor_test::write_file_with_folders(plain, "inside");
        (void) test.editor.ok("history.redo");
        CHECK(std::filesystem::exists(test.assets / "sky.png"));
        CHECK_FALSE(std::filesystem::exists(test.assets / "box"));
    }

    TEST_CASE("asset.delete_folder - keeping an owner exposes its texture and clearing removes export roots") {
        resolution_fixture test;
        auto &editor = test.editor;
        (void) editor.ok("component.remove", core::json::object({{"entity", test.sprite}, {"type", "sprite"}}));
        const auto paint = test.assets / "box/paint.cmat";
        editor_test::write_file_with_folders(paint, "{\"textures\":{\"baseColour\":\"" + test.sky + "\"}}");
        const auto imported = editor.ok("asset.import", core::json::object({{"source", "box/paint.cmat"}}));
        const auto id = imported.root()["uuid"].as_string();
        const auto list = core::json::array({"assets://box/paint.cmat", "assets://outside.bytes"});
        const auto assets = core::json::object({{"always_include", list}});
        (void) editor.ok("project.set_settings", core::json::object({
          {"settings", core::json::object({{"assets", assets}})}
        }));
        const auto file = editor.project_directory() / editor.context().project()->file_name();
        const auto before = editor_test::read_text_file(file);
        const auto command = "asset.delete_folder";
        auto args = test.ask("", "", true);
        const auto initial = editor.ok(command, args);
        REQUIRE(initial.root()["referenceRows"].size() == 1);
        CHECK(initial.root()["referenceRows"][0]["asset"].as_string() == id);
        args.set("resolutions", core::json::array({core::json::object({{"asset", id}, {"action", "keep"}})}));
        const auto kept = editor.ok(command, args);
        CHECK(kept.root()["referenceRows"].size() == 2);
        CHECK_FALSE(kept.root()["ready"].as_bool());
        // Changing the parent choice retires the child's decision too.
        args.set("resolutions", core::json::array({
          core::json::object({{"asset", id}, {"action", "clear"}}),
          core::json::object({{"asset", test.sky}, {"action", "keep"}})
        }));
        const auto clear = editor.ok(command, args);
        CHECK(clear.root()["referenceRows"].size() == 1);
        CHECK(clear.root()["deleteCount"].as_u64() == 2);
        (void) editor.ok(command, test.confirm(args));
        CHECK_FALSE(std::filesystem::exists(paint));
        const auto &roots = editor.context().project()->description().alwaysInclude;
        REQUIRE(roots.size() == 1);
        CHECK(roots.front() == "assets://outside.bytes");
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(file) == before);
        CHECK(std::filesystem::exists(paint));
    }

    TEST_CASE("asset.delete_folder - Undo and Redo carry a moved file with its later edits") {
        resolution_fixture test;
        auto &editor = test.editor;
        const auto home = test.assets / "box/sky.png";
        const auto moved = test.assets / "sky.png";
        editor_test::write_file_with_folders(test.assets / "box/extra.txt", "inside");
        (void) editor.ok("asset.delete_folder", test.confirm(test.ask("move", "assets://", true)));
        const auto first = editor_test::read_text_file(moved) + "painted";
        editor_test::write_file_with_folders(moved, first);
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(home) == first);
        CHECK(editor_test::read_text_file(test.assets / "box/extra.txt") == "inside");
        const auto second = first + " again";
        editor_test::write_file_with_folders(home, second);
        (void) editor.ok("history.redo");
        CHECK(editor_test::read_text_file(moved) == second);
        CHECK_FALSE(std::filesystem::exists(test.assets / "box"));
        CHECK(test.current() == test.sky);
    }

    TEST_CASE("asset.delete_folder - a script that names a moved file keeps its later edits") {
        const std::string before = "Scene.Load(\"assets://box/sky.png\");\n";
        const std::string after = "Scene.Load(\"assets://sky.png\");\n";
        resolution_fixture test;
        auto &editor = test.editor;
        const auto script = test.assets / "Doors.cs";
        editor_test::write_file_with_folders(script, before);
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        CONJURE_REQUIRE_OK(database.add_file("assets://Doors.cs"));
        editor_test::write_file_with_folders(test.assets / "box/extra.txt", "inside");
        (void) editor.ok("asset.delete_folder", test.confirm(test.ask("move", "assets://", true)));
        REQUIRE(editor_test::read_text_file(script) == after);
        editor_test::write_file_with_folders(script, "// added\n" + after);
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(script) == "// added\n" + before);
        CHECK(std::filesystem::exists(test.assets / "box/sky.png"));
        editor_test::write_file_with_folders(script, "// added\n" + before + "// and kept\n");
        (void) editor.ok("history.redo");
        CHECK(editor_test::read_text_file(script) == "// added\n" + after + "// and kept\n");
        // Without the path in it, the script has nothing to put back.
        editor_test::write_file_with_folders(script, "// rewritten\n");
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(script) == "// rewritten\n");
        CHECK(std::filesystem::exists(test.assets / "box/sky.png"));
    }

    TEST_CASE("asset.delete_folder - a folder goes and comes back without an index update for each file") {
        resolution_fixture test;
        auto &editor = test.editor;
        constexpr u64 FILES = 12;
        for (u64 index = 0; index < FILES; ++index) {
            (void) test.texture(std::format("box/deep/part_{}.png", index));
        }
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const auto part = database.find_by_path("assets://box/deep/part_7.png");
        REQUIRE(part.has_value());
        const auto request = test.confirm(test.ask("clear", "", true));
        const auto updates = [&](std::string_view command, const core::json::document &args) {
            const auto from = database.revision();
            (void) editor.ok(command, args);
            return database.revision() - from;
        };
        CHECK(updates("asset.delete_folder", request) < FILES);
        CHECK_FALSE(database.contains(*part));
        CHECK(updates("history.undo", core::json::document::object()) < FILES);
        CHECK(database.find_by_path("assets://box/deep/part_7.png") == part);
        CHECK(database.find_by_path("assets://box/sky.png").has_value());
        CHECK(updates("history.redo", core::json::document::object()) < FILES);
        CHECK_FALSE(database.contains(*part));
    }

    TEST_CASE("asset.delete_folder - a file name that no asset can have goes and comes back") {
        resolution_fixture test;
        auto &editor = test.editor;
        const auto take = test.assets / "box/Take #2.txt";
        editor_test::write_file_with_folders(take, "second");
        SUBCASE("the whole folder goes") {
            (void) editor.ok("asset.delete_folder", test.confirm(test.ask("clear", "", true)));
            CHECK_FALSE(std::filesystem::exists(test.assets / "box"));
            (void) editor.ok("history.undo");
            CHECK(editor_test::read_text_file(take) == "second");
            CHECK(test.current() == test.sky);
            (void) editor.ok("history.redo");
            CHECK_FALSE(std::filesystem::exists(test.assets / "box"));
        }
        SUBCASE("another file stays") {
            (void) editor.ok("asset.delete_folder", test.confirm(test.keep_another()));
            for (int pass = 0; pass < 2; ++pass) {
                CHECK(std::filesystem::exists(test.assets / "box/other.png"));
                CHECK_FALSE(std::filesystem::exists(take));
                (void) editor.ok("history.undo");
                CHECK(editor_test::read_text_file(take) == "second");
                CHECK(test.current() == test.sky);
                (void) editor.ok("history.redo");
            }
        }
    }

    TEST_CASE("asset.delete_folder - a link goes and comes back as a link, and what it shows stays") {
        const testing::temp_directory outside = {};
        editor_test::write_file_with_folders(outside.path() / "kept.txt", "kept");
        resolution_fixture test;
        auto &editor = test.editor;
        const auto link = test.assets / "box/link";
        const auto failure = testing::link_folder(outside.path(), link);
        REQUIRE_MESSAGE(failure.empty(), "cannot link a folder: " << failure);
        SUBCASE("the whole folder goes") {
            (void) editor.ok("asset.delete_folder", test.confirm(test.ask("clear", "", true)));
            for (int pass = 0; pass < 2; ++pass) {
                CHECK_FALSE(std::filesystem::exists(test.assets / "box"));
                CHECK(editor_test::read_text_file(outside.path() / "kept.txt") == "kept");
                (void) editor.ok("history.undo");
                const auto kind = core::vfs::native_kind_of(link);
                CONJURE_REQUIRE_OK(kind);
                CHECK(kind.value() == core::vfs::native_entry_kind::LINK);
                CHECK(editor_test::read_text_file(link / "kept.txt") == "kept");
                CHECK(test.current() == test.sky);
                (void) editor.ok("history.redo");
            }
        }
        SUBCASE("another file stays") {
            (void) editor.ok("asset.delete_folder", test.confirm(test.keep_another()));
            for (int pass = 0; pass < 2; ++pass) {
                CHECK(std::filesystem::exists(test.assets / "box/other.png"));
                CHECK_FALSE(core::vfs::native_kind_of(link).has_value());
                CHECK(editor_test::read_text_file(outside.path() / "kept.txt") == "kept");
                (void) editor.ok("history.undo");
                const auto kind = core::vfs::native_kind_of(link);
                CONJURE_REQUIRE_OK(kind);
                CHECK(kind.value() == core::vfs::native_entry_kind::LINK);
                CHECK(editor_test::read_text_file(link / "kept.txt") == "kept");
                CHECK(test.current() == test.sky);
                (void) editor.ok("history.redo");
            }
        }
        CHECK(editor_test::read_text_file(outside.path() / "kept.txt") == "kept");
    }

    TEST_CASE("asset.delete_folder - recovery puts back a link and a file whose name no asset can have") {
        const testing::temp_directory outside = {};
        editor_test::write_file_with_folders(outside.path() / "kept.txt", "kept");
        editor_test::headless_editor editor = {};
        const auto project = editor.project_directory();
        const auto assets = project / "assets";
        const auto session = project / ".conjure/undo/interrupted";
        const std::string slot = "0123456789abcdef.tmp";
        const auto parked = session / slot;
        // The power went when both were in the slot already and another file of their folder was not.
        editor_test::write_file_with_folders(assets / "box/other.txt", "other");
        editor_test::write_file_with_folders(parked / "0", "second take");
        const auto failure = testing::link_folder(outside.path(), parked / "1");
        REQUIRE_MESSAGE(failure.empty(), "cannot link a folder: " << failure);
        const auto file = moving::identity(parked / "0", false);
        CONJURE_REQUIRE_OK(file);
        const auto link = moving::identity(parked / "1", false, true);
        CONJURE_REQUIRE_OK(link);
        const auto row = [&](std::string_view name, std::string_view place, const std::string &id) {
            return core::json::object({
              {"from", std::format("assets/box/{}", name)},
              {"to", std::format(".conjure/undo/interrupted/{}/{}", slot, place)},
              {"temp", ""}, {"dir", false}, {"id", id}
            });
        };
        const auto note = core::json::object({
          {"projectFile", editor.context().project()->file_name()}, {"assets", "assets"},
          {"copySlot", slot}, {"resolution", true}, {"documents", core::json::document::array()},
          {"moves", core::json::array({row("Take #2.txt", "0", file.value()), row("link", "1", link.value())})}
        });
        editor_test::write_file_with_folders(session / "asset-move.json", note.to_string());
        REQUIRE(moving::pending(session));
        std::vector<std::string> warnings = {};
        CONJURE_REQUIRE_OK(moving::recover({project, assets}, session, &warnings));
        CHECK(warnings.empty());
        CHECK_FALSE(moving::pending(session));
        CHECK_FALSE(moving::disputed(session));
        CHECK(editor_test::read_text_file(assets / "box/Take #2.txt") == "second take");
        const auto kind = core::vfs::native_kind_of(assets / "box/link");
        CONJURE_REQUIRE_OK(kind);
        CHECK(kind.value() == core::vfs::native_entry_kind::LINK);
        CHECK(editor_test::read_text_file(assets / "box/link/kept.txt") == "kept");
        CHECK(editor_test::read_text_file(assets / "box/other.txt") == "other");
        CHECK_FALSE(core::vfs::native_kind_of(parked / "0").has_value());
        CHECK_FALSE(core::vfs::native_kind_of(parked / "1").has_value());
    }

    TEST_CASE("asset.delete - an asset that is a file link goes and comes back as a link") {
        resolution_fixture test;
        auto &editor = test.editor;
        const auto target = editor_test::write_tiny_png(editor.project_directory() / "outside/original.png");
        const auto picture = editor_test::read_text_file(target);
        const auto link = test.assets / "linked.png";
        std::error_code error = {};
        std::filesystem::create_symlink(target, link, error);
        if (error && CONJURE_PLATFORM_WINDOWS != 0) {
            MESSAGE("A file symlink requires Windows developer mode or privilege.");
            return;
        }
        REQUIRE_FALSE(error);
        const auto image = editor.ok("asset.import", core::json::object({{"source", "linked.png"}}));
        const std::string id(image.root()["uuid"].as_string());
        auto request = core::json::object({
          {"asset", id}, {"resolutions", core::json::document::array()}, {"dryRun", true}
        });
        SUBCASE("nothing uses it") {}
        SUBCASE("an entity uses it") {
            test.show(editor.create_entity("Linked"), id);
            request.set("resolutions", core::json::array({
              core::json::object({{"asset", id}, {"action", "clear"}})
            }));
        }
        (void) editor.ok("asset.delete", test.confirm(request));
        for (int pass = 0; pass < 2; ++pass) {
            CHECK_FALSE(core::vfs::native_kind_of(link).has_value());
            CHECK_FALSE(std::filesystem::exists(test.assets / "linked.png.meta"));
            CHECK(editor_test::read_text_file(target) == picture);
            (void) editor.ok("history.undo");
            CHECK(std::filesystem::is_symlink(link));
            CHECK(std::filesystem::exists(test.assets / "linked.png.meta"));
            CHECK(editor_test::read_text_file(target) == picture);
            (void) editor.ok("history.redo");
        }
    }

    TEST_CASE("asset.delete_folder - Redo sees an edit that kept the size and put the write time back") {
        resolution_fixture test;
        auto &editor = test.editor;
        const auto note = test.assets / "box/deep/note.txt";
        editor_test::write_file_with_folders(note, "inside");
        (void) editor.ok("asset.delete_folder", test.confirm(test.ask("clear", "", true)));
        (void) editor.ok("history.undo");
        std::error_code error = {};
        const auto written = std::filesystem::last_write_time(note, error);
        REQUIRE_FALSE(error);
        editor_test::write_file_with_folders(note, "edited");
        std::filesystem::last_write_time(note, written, error);
        REQUIRE_FALSE(error);
        CHECK_FALSE(editor.send("history.redo").ok);
        CHECK(editor_test::read_text_file(note) == "edited");
        CHECK(test.current() == test.sky);
        // The same bytes are fine again, whatever the times say.
        editor_test::write_file_with_folders(note, "inside");
        (void) editor.ok("history.redo");
        CHECK_FALSE(std::filesystem::exists(test.assets / "box"));
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(note) == "inside");
    }

    TEST_CASE("asset.delete_folder - the files still in use come in the order of their paths") {
        resolution_fixture test;
        for (const std::string_view name : {"d.png", "a.png", "e.png", "c.png", "b.png"}) {
            test.show(test.editor.create_entity(name), test.texture(std::format("box/{}", name)));
        }
        const auto preview = test.editor.ok("asset.delete_folder", test.ask({}, {}, true));
        std::string paths = "";
        for (const auto row : preview.root()["referenceRows"]) {
            paths += std::format("{} ", row["path"].as_string());
        }
        CHECK(paths == "assets://box/a.png assets://box/b.png assets://box/c.png assets://box/d.png "
          "assets://box/e.png assets://box/sky.png ");
    }

    TEST_CASE("asset.delete_folder - a font that moves out takes its glyph list along") {
        constexpr std::string_view LIST =
          R"({"format":"conjure.font_glyphs","version":1,"characters":[97],"sizesPx":[16],"outlinesPx":[]})";
        editor_test::headless_editor_options options = {};
        options.withScene = false;
        options.extraProjectJson = R"("ui":{"default_font":"assets://box/title.font.json"})";
        options.beforeStart = [&](const std::filesystem::path &project) {
            const auto box = project / "assets/box";
            editor_test::write_file_with_folders(
              box / "title.font.json",
              R"({"format":"conjure.font","version":1,"faces":{"regular":"face.ttf"},"render":{"mode":"DYNAMIC"}})"
            );
            editor_test::write_file_with_folders(box / "title.glyphs.json", LIST);
            editor_test::write_file_with_folders(box / "extra.txt", "extra");
            std::error_code error = {};
            std::filesystem::copy_file(
              core::executable_directory() / "engine/fonts/inter/Inter-Regular.ttf", box / "face.ttf", error
            );
            REQUIRE_FALSE(error);
        };
        editor_test::headless_editor editor(options);
        const auto assets = editor.project_directory() / "assets";
        const auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const auto list = database.find_by_path("assets://box/title.glyphs.json");
        REQUIRE(list.has_value());
        const auto before = editor_test::project_file_snapshot(editor.project_directory());
        auto choices = core::json::document::array();
        for (const std::string_view path : {"assets://box/title.font.json", "assets://box/face.ttf"}) {
            const auto id = database.find_by_path(path);
            REQUIRE_MESSAGE(id.has_value(), path);
            choices.push_back(core::json::object({
              {"asset", id->to_string()}, {"action", "move"}, {"to", "assets://"}
            }));
        }
        auto request = core::json::object({{"path", "assets://box"}, {"resolutions", choices}, {"dryRun", true}});
        const auto preview = editor.ok("asset.delete_folder", request);
        // No question about the list: it can't be of use anywhere else.
        CHECK(preview.root()["referenceRows"].size() == 2);
        CHECK(preview.root()["moveCount"].as_u64() == 3);
        CHECK(preview.root()["deleteCount"].as_u64() == 1);
        request.set("expected", preview.root()["expected"]);
        request.set("dryRun", false);
        (void) editor.ok("asset.delete_folder", request);
        for (int pass = 0; pass < 2; ++pass) {
            CHECK_FALSE(std::filesystem::exists(assets / "box"));
            CHECK(std::filesystem::exists(assets / "title.font.json"));
            CHECK(std::filesystem::exists(assets / "face.ttf"));
            CHECK(editor_test::read_text_file(assets / "title.glyphs.json") == LIST);
            CHECK(database.find_by_path("assets://title.glyphs.json") == list);
            (void) editor.ok("history.undo");
            CHECK(editor_test::project_file_snapshot(editor.project_directory()) == before);
            CHECK(database.find_by_path("assets://box/title.glyphs.json") == list);
            (void) editor.ok("history.redo");
        }
    }

    TEST_CASE("asset.delete - a model that spells its texture in another letter case still uses it") {
        resolution_fixture test;
        auto &editor = test.editor;
        editor_test::write_file_with_folders(
          test.assets / "tree.gltf", R"({"asset":{"version":"2.0"},"images":[{"uri":"Box/Sky.png"}]})"
        );
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        CONJURE_REQUIRE_OK(database.add_file("assets://tree.gltf"));
        const auto preview = editor.ok("asset.delete", test.ask(""));
        const auto row = preview.root()["referenceRows"][0];
        std::vector<std::string> users = {};
        for (const auto user : row["users"]) {
            users.emplace_back(user.as_string());
        }
        CHECK(std::ranges::find(users, "assets://tree.gltf") != users.end());
        CHECK_FALSE(row["reason"].as_string().empty());
        const auto refused = editor.send("asset.delete", test.ask("clear"));
        CHECK_FALSE(refused.ok);
        CHECK(texts(refused.errorDetails.root()["references"]) == std::vector<std::string>{"assets://tree.gltf"});
        CHECK(std::filesystem::exists(test.assets / "box/sky.png"));
    }

    TEST_CASE("asset.delete_folder - a model outside that spells its texture in another letter case still uses it") {
        editor_test::headless_editor editor = {};
        const auto assets = editor.project_directory() / "assets";
        (void) editor_test::write_tiny_png(assets / "box/sky.png");
        if (!std::filesystem::exists(assets / "Box/Sky.png")) {
            MESSAGE("This volume tells letter case apart, so the model would name another file.");
            return;
        }
        // The importer reads only the images that a texture uses.
        editor_test::write_file_with_folders(assets / "tree.gltf", R"({
          "asset":{"version":"2.0"},"images":[{"uri":"Box/Sky.png"}],"textures":[{"source":0}]
        })");
        for (const std::string_view name : {"box/sky.png", "tree.gltf"}) {
            (void) editor.ok("asset.import", core::json::object({{"source", name}}));
        }
        auto args = core::json::object({{"path", "assets://box"}, {"dryRun", true}});
        const auto preview = editor.ok("asset.delete_folder", args);
        std::vector<std::string> users = {};
        for (const auto user : preview.root()["references"]) {
            users.emplace_back(user.as_string());
        }
        CHECK(std::ranges::find(users, "assets://tree.gltf") != users.end());
        CHECK(preview.root()["usedCount"].as_u64() == 1);
        args.set("dryRun", false);
        args.set("expected", preview.root()["expected"]);
        CHECK_FALSE(editor.send("asset.delete_folder", args).ok);
        CHECK(std::filesystem::exists(assets / "box/sky.png"));
    }

    TEST_CASE("asset.delete - a font that spells its face in another letter case still uses it") {
        editor_test::headless_editor_options options = {};
        options.beforeStart = [](const std::filesystem::path &project) {
            std::error_code error = {};
            std::filesystem::create_directories(project / "assets", error);
            REQUIRE_FALSE(error);
            std::filesystem::copy_file(
              core::executable_directory() / "engine/fonts/inter/Inter-Regular.ttf", project / "assets/face.ttf", error
            );
            REQUIRE_FALSE(error);
        };
        editor_test::headless_editor editor(options);
        const auto assets = editor.project_directory() / "assets";
        if (!std::filesystem::exists(assets / "Face.ttf")) {
            MESSAGE("This volume tells letter case apart, so the font would name another file.");
            return;
        }
        editor_test::write_file_with_folders(
          assets / "title.font.json",
          R"({"format":"conjure.font","version":1,"faces":{"regular":"Face.ttf"},"render":{"mode":"DYNAMIC"}})"
        );
        (void) editor.ok("asset.import", core::json::object({{"source", "title.font.json"}}));
        const auto face = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database()).find_by_path("assets://face.ttf");
        REQUIRE(face.has_value());
        const auto preview = editor.ok("asset.delete", core::json::object({
          {"asset", face->to_string()}, {"resolutions", core::json::document::array()}, {"dryRun", true}
        }));
        REQUIRE(preview.root()["referenceRows"].size() == 1);
        std::vector<std::string> users = {};
        for (const auto user : preview.root()["referenceRows"][0]["users"]) {
            users.emplace_back(user.as_string());
        }
        CHECK(std::ranges::find(users, "assets://title.font.json") != users.end());
        CHECK_FALSE(preview.root()["ready"].as_bool());
    }

    TEST_CASE("asset.delete - a registry that Conjure can't read is refused and nothing changes") {
        editor_test::headless_editor editor = {};
        (void) editor.ok("ui.create", core::json::object({{"path", "assets://ui/hud.ui.json"}, {"kind", "SCREEN"}}));
        const auto folder = editor.project_directory() / "assets/ui";
        // JSON as it should be, but no name of a registration holds a space.
        const std::string original = R"({
          "format":"conjure.ui_registry","version":1,
          "instances":[{"name":"Hud","asset":"assets://ui/hud.ui.json","create":"STARTUP"},
            {"name":"Menu 2","asset":"assets://ui/menu.ui.json","create":"STARTUP"}]
        })";
        std::vector<ui::ui_diagnostic> problems = {};
        REQUIRE_FALSE(ui::parse_registry_document(original, problems).has_value());
        editor_test::write_file_with_folders(folder / "project.uiregistry.json", original);
        const auto document = editor_test::read_text_file(folder / "hud.ui.json");
        const auto hud = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database()).find_by_path(
          "assets://ui/hud.ui.json"
        );
        REQUIRE(hud.has_value());
        const auto id = hud->to_string();
        auto args = core::json::object({
          {"asset", id}, {"dryRun", true},
          {"resolutions", core::json::array({core::json::object({{"asset", id}, {"action", "clear"}})})}
        });
        const auto preview = editor.ok("asset.delete", args);
        REQUIRE(preview.root()["ready"].as_bool());
        args.set("dryRun", false);
        args.set("expected", preview.root()["expected"]);
        const auto refused = editor.send("asset.delete", args);
        CHECK_FALSE(refused.ok);
        CHECK(refused.errorMessage.find("Repair ui/project.uiregistry.json") != std::string::npos);
        CHECK(editor_test::read_text_file(folder / "project.uiregistry.json") == original);
        CHECK(editor_test::read_text_file(folder / "hud.ui.json") == document);
    }

    TEST_CASE("asset.delete - clearing a UI file only clears the start choice if that file supplied it") {
        editor_test::headless_editor editor = {};
        for (const auto *path : {"ui/hud", "ui/menu"}) {
            (void) editor.ok("ui.create", core::json::object({
              {"path", path}, {"kind", "SCREEN"}, {"register", true}, {"showOnStart", true}
            }));
        }
        const auto file = editor.project_directory() / "assets/ui/project.uiregistry.json";
        const auto before = editor_test::read_text_file(file);
        for (const auto *path : {"assets://ui/hud.ui.json", "assets://ui/menu.ui.json"}) {
            const auto asset = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database()).find_by_path(path);
            REQUIRE(asset.has_value());
            const auto id = asset->to_string();
            auto args = core::json::object({
              {"asset", id}, {"dryRun", true},
              {"resolutions", core::json::array({core::json::object({{"asset", id}, {"action", "clear"}})})}
            });
            const auto preview = editor.ok("asset.delete", args);
            REQUIRE(preview.root()["ready"].as_bool());
            args.set("dryRun", false);
            args.set("expected", preview.root()["expected"]);
            (void) editor.ok("asset.delete", args);
            const auto registry = core::json::document::parse(editor_test::read_text_file(file));
            CONJURE_REQUIRE_OK(registry);
            const auto remaining = registry->root()["instances"][0]["name"].as_string();
            CHECK(registry->root()["startScreen"].as_string() == (remaining == "Menu" ? "Menu" : ""));
            (void) editor.ok("history.undo");
            CHECK(editor_test::read_text_file(file) == before);
        }
    }

    TEST_CASE("asset.delete - clearing a registration removes it and leaves a registry Conjure can read") {
        editor_test::headless_editor editor = {};
        for (const auto *path : {"assets://ui/hud.ui.json", "assets://ui/menu.ui.json"}) {
            (void) editor.ok("ui.create", core::json::object({{"path", path}, {"kind", "SCREEN"}}));
        }
        const auto file = editor.project_directory() / "assets/ui/project.uiregistry.json";
        const std::string original = R"({
          "format":"conjure.ui_registry","version":1,
          "instances":[{"name":"Hud","asset":"assets://ui/hud.ui.json","create":"STARTUP"},
            {"name":"Menu","asset":"assets://ui/menu.ui.json","create":"STARTUP"}]
        })";
        editor_test::write_file_with_folders(file, original);
        (void) editor.ok("asset.reimport", core::json::object({{"asset", "assets://ui/project.uiregistry.json"}}));
        const auto hud = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database()).find_by_path(
          "assets://ui/hud.ui.json"
        );
        REQUIRE(hud.has_value());
        const auto id = hud->to_string();
        auto args = core::json::object({
          {"asset", id}, {"dryRun", true},
          {"resolutions", core::json::array({core::json::object({{"asset", id}, {"action", "clear"}})})}
        });
        const auto preview = editor.ok("asset.delete", args);
        REQUIRE(preview.root()["ready"].as_bool());
        args.set("dryRun", false);
        args.set("expected", preview.root()["expected"]);
        (void) editor.ok("asset.delete", args);
        for (int pass = 0; pass < 2; ++pass) {
            std::vector<ui::ui_diagnostic> problems = {};
            const auto listed = ui::parse_registry_document(editor_test::read_text_file(file), problems);
            CONJURE_REQUIRE_OK(listed);
            REQUIRE(listed.value().instances.size() == 1);
            CHECK(listed.value().instances.front().name == "Menu");
            CHECK(listed.value().instances.front().asset == "assets://ui/menu.ui.json");
            (void) editor.ok("history.undo");
            CHECK(editor_test::read_text_file(file) == original);
            (void) editor.ok("history.redo");
        }
    }

    TEST_CASE("asset.delete - clearing a prefab unpacks its instances in the open scene and in other files") {
        editor_test::headless_editor editor = {};
        const auto assets = editor.project_directory() / "assets";
        const auto deck = editor.create_entity("Deck");
        const auto tail = editor.create_entity("Tail", deck);
        const auto made = editor.ok("prefab.create", core::json::object({{"entity", deck}, {"path", "deck"}}));
        const auto id = std::string(made.root()["uuid"].as_string());
        const auto card = editor.create_entity("Card");
        const auto face = editor.create_entity("Face", card);
        const auto nested = editor.ok("prefab.create", core::json::object({{"entity", card}, {"path", "card"}}));
        const auto other = std::string(nested.root()["uuid"].as_string());
        (void) editor.ok("entity.set_parent", core::json::object({{"entity", card}, {"parent", deck}, {"index", 0}}));
        (void) editor.ok("scene.save_as", core::json::object({{"path", "scenes/table"}}));
        (void) editor.ok("scene.save_as", core::json::object({{"path", "scenes/other"}}));
        const auto closed = assets / "scenes/table.scene.json";
        const auto open = assets / "scenes/other.scene.json";
        const auto before = editor_test::read_text_file(closed);
        const auto scene = editor.serialised_scene();
        const auto marks = [](std::string_view text, std::string_view name) {
            return core::str::split(text, name).size() - 1;
        };
        // A scene's file has each copy as one row: the deck, and the card inside it.
        const auto copies = [](std::string_view text) {
            const auto parsed = core::json::document::parse(text);
            CONJURE_REQUIRE_OK(parsed);
            auto file = scene::read_prefab_file(parsed->root(), "scene");
            CONJURE_REQUIRE_OK(file);
            return std::move(file).value().instances;
        };
        REQUIRE(marks(before, id) == 1);
        REQUIRE(copies(before).size() == 2);
        const auto ask = [&](std::string_view action) {
            return core::json::object({
              {"asset", id}, {"dryRun", true},
              {"resolutions", core::json::array({
                core::json::object({{"asset", id}, {"action", action}, {"to", action == "replace" ? other : ""}})
              })}
            });
        };
        // An instance holds entities of its own prefab, so naming another prefab would leave it broken.
        CHECK_FALSE(editor.send("asset.delete", ask("replace")).ok);
        auto args = ask("clear");
        const auto preview = editor.ok("asset.delete", args);
        CHECK_FALSE(preview.root()["referenceRows"][0]["canReplace"].as_bool());
        args.set("dryRun", false);
        args.set("expected", preview.root()["expected"]);
        (void) editor.ok("asset.delete", args);
        const auto holds = [&](const std::string &entity, std::string_view component) {
            const auto info = editor.ok("entity.get", core::json::object({{"entity", entity}}));
            return info.root()["components"].contains(component);
        };
        for (int pass = 0; pass < 2; ++pass) {
            CHECK_FALSE(std::filesystem::exists(assets / "deck.prefab.json"));
            for (const auto &entity : {deck, tail}) {
                CHECK_FALSE(holds(entity, "conjure.scene.prefab_instance"));
                CHECK_FALSE(holds(entity, "conjure.scene.prefab_link"));
            }
            CHECK(holds(card, "conjure.scene.prefab_instance"));
            CHECK(holds(face, "conjure.scene.prefab_link"));
            for (const auto &file : {closed, open}) {
                const auto text = editor_test::read_text_file(file);
                CHECK(marks(text, id) == 0);
                CHECK(marks(text, other) == 1);
                // The card is the one copy left, and the deck's parts are the scene's own.
                const auto left = copies(text);
                REQUIRE(left.size() == 1);
                CHECK(left[0].prefab.to_string() == other);
                CHECK(text.find("\"Tail\"") != std::string::npos);
            }
            (void) editor.ok("history.undo");
            CHECK(editor.serialised_scene() == scene);
            CHECK(holds(deck, "conjure.scene.prefab_instance"));
            CHECK(holds(tail, "conjure.scene.prefab_link"));
            CHECK(editor_test::read_text_file(closed) == before);
            (void) editor.ok("history.redo");
        }
    }

    TEST_CASE("asset.delete - an unknown class vetoes guessing about a list of UUID strings") {
        resolution_fixture test;
        (void) test.editor.ok("prefab.create", core::json::object({{"entity", test.sprite}, {"path", "item"}}));
        const auto file = test.assets / "item.prefab.json";
        auto saved = core::json::document::parse_file(file);
        CONJURE_REQUIRE_OK(saved);
        const auto script = core::json::object({
          {"class", "Game.Unavailable"}, {"fields", core::json::object({{"values", core::json::array({test.sky})}})}
        });
        REQUIRE(saved.value().set_pointer(
          editor_test::components_pointer(saved.value().root(), 0) + "conjure.scripting.script_component",
          core::json::object({{"scripts", core::json::array({script})}})
        ));
        CONJURE_REQUIRE_OK(saved.value().write_file(file, true));
        const auto original = editor_test::read_text_file(file);
        const auto preview = test.editor.ok("asset.delete", test.ask(""));
        const auto row = preview.root()["referenceRows"][0];
        CHECK_FALSE(row["reason"].as_string().empty());
        const auto refused = test.editor.send("asset.delete", test.ask("clear"));
        CHECK_FALSE(refused.ok);
        const auto details = refused.errorDetails.root();
        CHECK(texts(details["references"]) == std::vector<std::string>{"assets://item.prefab.json"});
        CHECK_FALSE(details["missingSource"].as_bool(true));
        CHECK(editor_test::read_text_file(file) == original);
        CHECK(test.current() == test.sky);
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("asset.delete - a known script list in a prefab and the live scene leaves ordinary strings alone") {
        using kind = scripting::script_field_kind;
        resolution_fixture test;
        auto &editor = test.editor;
        auto &classes = CONJURE_REQUIRE_NOT_NULL(editor.context().scripting()).classes_mutable();
        scripting::script_class_info type = {};
        type.fullName = "Game.Art";
        type.hash = scripting::script_name_hash(type.fullName);
        const auto add = [&](std::string_view name, kind fieldKind) {
            auto &field = type.fields.emplace_back();
            field.name = std::string(name);
            field.hash = scripting::script_name_hash(name);
            field.kind = fieldKind;
        };
        add("label", kind::STRING);
        add("icons", kind::LIST);
        type.fields.back().elementKind = kind::ASSET;
        classes.begin_staging();
        CONJURE_REQUIRE_OK(classes.stage_class(std::move(type)));
        classes.commit_staging();
        const auto fields = core::json::object({
          {"icons", core::json::array({"", test.sky})}, {"label", test.sky}
        });
        (void) editor.ok("script.attach", core::json::object({
          {"entity", test.sprite}, {"className", "Game.Art"}, {"fields", fields}
        }));
        (void) editor.ok("prefab.create", core::json::object({{"entity", test.sprite}, {"path", "banner"}}));
        const auto file = test.assets / "banner.prefab.json";
        const auto before = editor_test::read_text_file(file);
        const auto verify = [&](std::string_view expected) {
            const auto disk = core::json::document::parse_file(file);
            CONJURE_REQUIRE_OK(disk);
            const auto saved = disk.value().root().at_pointer(
              editor_test::components_pointer(disk.value().root(), 0) +
                "conjure.scripting.script_component/scripts/0/fields"
            );
            const auto live = editor.ok("component.get", core::json::object({
              {"entity", test.sprite}, {"path", "script"}
            }));
            for (const auto view : {saved, live.root()["value"]["scripts"][0]["fields"]}) {
                REQUIRE(view["icons"].size() == 2);
                CHECK(view["icons"][1].as_string() == expected);
                CHECK(view["label"].as_string() == test.sky);
            }
        };
        (void) editor.ok("asset.delete", test.confirm(test.ask("clear")));
        verify("");
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(file) == before);
        verify(test.sky);
    }
#endif

    TEST_CASE("asset.delete - removing a texture clears both material slots and preserves neighbouring bytes") {
        resolution_fixture test;
        const std::string original = "{ \"textures\" : { \"normal\":\"" + test.sky +
          "\", \"baseColour\":\"" + test.sky + "\" }, \"metallicFactor\": 0.5000 }\n";
        const auto file = test.assets / "paint.cmat";
        editor_test::write_file_with_folders(file, original);
        (void) test.editor.ok("asset.import", core::json::object({{"source", "paint.cmat"}}));
        (void) test.editor.ok("asset.delete", test.confirm(test.ask("clear")));
        CHECK(editor_test::read_text_file(file) ==
          "{ \"textures\" : { \"normal\":null, \"baseColour\":null }, \"metallicFactor\": 0.5000 }\n");
        (void) test.editor.ok("history.undo");
        CHECK(editor_test::read_text_file(file) == original);
    }

    TEST_CASE("asset.delete_folder - one file takes a different answer for each asset it names") {
        resolution_fixture test;
        auto &editor = test.editor;
        const auto other = test.texture("box/other.png");
        const auto stone = test.texture("stone.png");
        const auto material = [](const std::string &colour, const std::string &normal) {
            return "{ \"textures\" : { \"normal\":" + normal + ", \"baseColour\":" + colour +
              " }, \"metallicFactor\": 0.5000 }\n";
        };
        const auto original = material("\"" + test.sky + "\"", "\"" + other + "\"");
        const auto file = test.assets / "paint.cmat";
        editor_test::write_file_with_folders(file, original);
        (void) editor.ok("asset.import", core::json::object({{"source", "paint.cmat"}}));
        auto request = test.ask("clear", "", true);
        request.set("resolutions", core::json::array({
          core::json::object({{"asset", test.sky}, {"action", "clear"}}),
          core::json::object({{"asset", other}, {"action", "replace"}, {"to", stone}})
        }));
        (void) editor.ok("asset.delete_folder", test.confirm(request));
        CHECK(editor_test::read_text_file(file) == material("null", "\"" + stone + "\""));
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(file) == original);
    }

    TEST_CASE("asset.delete - the project icon is a use of its picture, and clearing takes it from the file") {
        resolution_fixture test;
        auto &editor = test.editor;
        (void) editor.ok("component.remove", core::json::object({{"entity", test.sprite}, {"type", "sprite"}}));
        (void) editor.ok("project.set_settings", core::json::object({
          {"settings", core::json::object({{"icon", "assets://box/sky.png"}})}
        }));
        const engine::project &project = CONJURE_REQUIRE_NOT_NULL(editor.context().project());
        CHECK(project.description().icon == "assets://box/sky.png");
        const auto preview = editor.ok("asset.delete", test.ask(""));
        REQUIRE(preview.root()["referenceRows"].size() == 1);
        CHECK(preview.root()["referenceRows"][0]["users"].size() == 1);
        CHECK_FALSE(preview.root()["ready"].as_bool());
        (void) editor.ok("asset.delete", test.confirm(test.ask("clear")));
        CHECK(project.description().icon.empty());
        (void) editor.ok("history.undo");
        CHECK(project.description().icon == "assets://box/sky.png");
        // Another picture takes its place.
        const std::string other = test.texture("other.png");
        (void) editor.ok("asset.delete", test.confirm(test.ask("replace", other)));
        CHECK(project.description().icon == "assets://other.png");
    }

    TEST_CASE("asset.delete - an outside edit to the proposed replacement cancels consent") {
        resolution_fixture test;
        const auto stone = test.texture("stone.png");
        const auto request = test.confirm(test.ask("replace", stone));
        editor_test::write_file_with_folders(test.assets / "stone.png.meta", "outside");
        CHECK_FALSE(test.editor.send("asset.delete", request).ok);
        CHECK(test.current() == test.sky);
        CHECK(std::filesystem::exists(test.assets / "box/sky.png"));
        CHECK(editor_test::read_text_file(test.assets / "stone.png.meta") == "outside");
    }

    TEST_CASE("asset.delete - a late live conflict puts files and records back and leaves Undo retryable") {
        resolution_fixture test;
        auto &editor = test.editor;
        const auto stone = test.texture("stone.png");
        const auto other = test.texture("other.png");
        // The sky is shown by the scene's own sprite, and by a prefab's file.
        const auto item = editor.create_entity("Item");
        test.show(item, test.sky);
        (void) editor.ok("prefab.create", core::json::object({{"entity", item}, {"path", "item"}}));
        const auto file = test.assets / "item.prefab.json";
        const auto before = editor_test::read_text_file(file);
        (void) editor.ok("asset.delete", test.confirm(test.ask("replace", stone)));
        const auto replaced = editor_test::read_text_file(file);
        const auto cursor = editor.context().undo().cursor();
        const auto change = [&](const std::string &id) {
            // Simulate a change to the live owner without appending another history entry.
            const command_request edit{"component.set", core::json::object({
              {"entity", test.sprite}, {"path", "sprite.texture"}, {"value", id}
            })};
            CONJURE_REQUIRE_OK(editor.context().dispatcher().dispatch_replays(std::span(&edit, 1), 0));
        };
        change(other);
        REQUIRE_FALSE(editor.send("history.undo").ok);
        CHECK(editor.context().undo().cursor() == cursor);
        CHECK(editor_test::read_text_file(file) == replaced);
        CHECK_FALSE(std::filesystem::exists(test.assets / "box/sky.png"));
        CHECK_FALSE(std::filesystem::exists(test.assets / "box/sky.png.meta"));
        CHECK_FALSE(editor.context().asset_database()->find_by_path("assets://box/sky.png").has_value());
        change(stone);
        (void) editor.ok("history.undo");
        CHECK(test.current() == test.sky);
        CHECK(editor_test::read_text_file(file) == before);
    }

    TEST_CASE("asset.delete - Undo of a replacement in a prefab keeps a copy's later texture as its own change") {
        resolution_fixture test;
        auto &editor = test.editor;
        const auto stone = test.texture("stone.png");
        const auto other = test.texture("other.png");
        // The sprite becomes a copy of a prefab: the texture is the prefab's, and the replacement changes its file.
        (void) editor.ok("prefab.create", core::json::object({{"entity", test.sprite}, {"path", "item"}}));
        const auto file = test.assets / "item.prefab.json";
        const auto before = editor_test::read_text_file(file);
        (void) editor.ok("asset.delete", test.confirm(test.ask("replace", stone)));
        const auto replaced = editor_test::read_text_file(file);
        REQUIRE(replaced != before);
        REQUIRE(test.current() == stone);
        const auto cursor = editor.context().undo().cursor();
        // The copy gets another texture without a history entry of its own. That is the copy's own change, and
        // nothing the step did, so Undo has nothing to collide with.
        const command_request edit{"component.set", core::json::object({
          {"entity", test.sprite}, {"path", "sprite.texture"}, {"value", other}
        })};
        CONJURE_REQUIRE_OK(editor.context().dispatcher().dispatch_replays(std::span(&edit, 1), 0));
        (void) editor.ok("history.undo");
        CHECK(editor.context().undo().cursor() == cursor - 1);
        CHECK(test.current() == other);
        CHECK(editor_test::read_text_file(file) == before);
        CHECK(std::filesystem::exists(test.assets / "box/sky.png"));
        (void) editor.ok("history.redo");
        CHECK(editor.context().undo().cursor() == cursor);
        CHECK(test.current() == other);
        CHECK(editor_test::read_text_file(file) == replaced);
        CHECK_FALSE(std::filesystem::exists(test.assets / "box/sky.png"));
    }

    TEST_CASE("asset.delete - Redo rechecks the replacement before writing any references") {
        resolution_fixture test;
        const auto stone = test.texture("stone.png");
        (void) test.editor.ok("asset.delete", test.confirm(test.ask("replace", stone)));
        (void) test.editor.ok("history.undo");
        const auto file = test.assets / "stone.png";
        std::filesystem::rename(file, test.assets / "away.png");
        CHECK_FALSE(test.editor.send("history.redo").ok);
        CHECK(test.current() == test.sky);
        CHECK(std::filesystem::exists(test.assets / "box/sky.png"));
        std::filesystem::rename(test.assets / "away.png", file);
        (void) test.editor.ok("history.redo");
        CHECK(test.current() == stone);
    }

    TEST_CASE("asset.delete - a new user outside the editor blocks Redo until restored") {
        resolution_fixture test;
        const auto stone = test.texture("stone.png");
        const auto file = test.assets / "paint.cmat";
        const auto owner = [](const std::string &id) {
            return "{\"textures\":{\"baseColour\":\"" + id + "\"}}";
        };
        editor_test::write_file_with_folders(file, owner(stone));
        (void) test.editor.ok("asset.import", core::json::object({{"source", "paint.cmat"}}));
        (void) test.editor.ok("asset.delete", test.confirm(test.ask("clear")));
        (void) test.editor.ok("history.undo");
        editor_test::write_file_with_folders(file, owner(test.sky));
        CHECK_FALSE(test.editor.send("history.redo").ok);
        CHECK(test.current() == test.sky);
        CHECK(std::filesystem::exists(test.assets / "box/sky.png"));
        editor_test::write_file_with_folders(file, owner(stone));
        (void) test.editor.ok("history.redo");
        CHECK(test.current().empty());
    }

    TEST_CASE("asset.delete - Play cannot apply edits approved in the editor") {
        resolution_fixture test;
        const auto request = test.confirm(test.ask("clear"));
        (void) test.editor.ok("play.start");
        CHECK_FALSE(test.editor.send("asset.delete", request).ok);
        CHECK(std::filesystem::exists(test.assets / "box/sky.png"));
        (void) test.editor.ok("play.stop");
        CHECK(test.current() == test.sky);
    }

    TEST_CASE("asset.delete - a returning source and sidecar both invalidate missing consent") {
        resolution_fixture test;
        const auto path = test.assets / "box/sky.png";
        const auto meta = test.assets / "box/sky.png.meta";
        REQUIRE(std::filesystem::remove(path));
        REQUIRE(std::filesystem::remove(meta));
        const auto request = test.confirm(test.ask("clear"));
        SUBCASE("the source returned") {
            editor_test::write_file_with_folders(path, "new");
        }
        SUBCASE("another owner supplied metadata") {
            editor_test::write_file_with_folders(meta, "new");
        }
        CHECK_FALSE(test.editor.send("asset.delete", request).ok);
        CHECK(test.current() == test.sky);
        const auto &returned = std::filesystem::exists(path) ? path : meta;
        CHECK(editor_test::read_text_file(returned) == "new");
    }

    TEST_CASE("asset.delete - clearing a missing record never recreates the missing source") {
        resolution_fixture test;
        const auto path = test.assets / "box/sky.png";
        REQUIRE(std::filesystem::remove(path));
        (void) test.editor.ok("asset.delete", test.confirm(test.ask("clear")));
        CHECK(test.current().empty());
        (void) test.editor.ok("history.undo");
        CHECK(test.current() == test.sky);
        CHECK_FALSE(std::filesystem::exists(path));
    }

    TEST_CASE("asset.delete - with force a missing file goes and only a place that can't be cleared still names it") {
        resolution_fixture test;
        auto &editor = test.editor;
        const auto id = core::uuid::parse(test.sky);
        REQUIRE(id.has_value());
        const std::vector<std::string> dead = {std::string(KEEPER)};
        const auto keeper = test.keeper(test.sky);
        const auto kept = editor_test::read_text_file(keeper);
        const auto paint = test.assets / "paint.cmat";
        editor_test::write_file_with_folders(paint, test.material());
        (void) editor.ok("asset.import", core::json::object({{"source", "paint.cmat"}}));
        const auto file = test.assets / "box/sky.png";
        const auto meta = test.assets / "box/sky.png.meta";
        REQUIRE(std::filesystem::remove(file));
        auto request = test.ask("clear");
        request.set("force", true);
        const auto preview = editor.ok("asset.delete", request);
        const auto row = preview.root()["referenceRows"][0];
        CHECK(row["users"].size() == 3);
        CHECK(texts(row["deadLinks"]) == dead);
        CHECK(preview.root()["ready"].as_bool());
        const auto done = editor.ok("asset.delete", test.confirm(request));
        CHECK(texts(done.root()["brokenReferences"]) == dead);
        {
            auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
            for (int pass = 0; pass < 2; ++pass) {
                CHECK(test.current().empty());
                CHECK(editor_test::read_text_file(paint).find(test.sky) == std::string::npos);
                CHECK(editor_test::read_text_file(keeper) == kept);
                CHECK_FALSE(database.contains(*id));
                CHECK_FALSE(std::filesystem::exists(meta));
                // One step for the references and the record. The file itself was gone before.
                (void) editor.ok("history.undo");
                CHECK(test.current() == test.sky);
                CHECK(editor_test::read_text_file(paint) == test.material());
                CHECK(editor_test::read_text_file(keeper) == kept);
                CHECK(database.find_by_path(SKY) == id);
                CHECK(std::filesystem::exists(meta));
                CHECK_FALSE(std::filesystem::exists(file));
                (void) editor.ok("history.redo");
            }
            CHECK(test.current().empty());
            CONJURE_REQUIRE_OK(database.scan());
            CHECK_FALSE(database.contains(*id));
        }
        const auto project = editor.project_directory();
        editor.trust_project(project);
        (void) editor.ok("project.open", core::json::object({{"path", project.generic_string()}, {"discard", true}}));
        editor.pump(1);
        REQUIRE_FALSE(editor.application().has_pending_project_open());
        CHECK_FALSE(CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database()).contains(*id));
    }

    TEST_CASE("asset.delete - with force a missing model goes as a whole while two of its parts are in use") {
        resolution_fixture test;
        auto &editor = test.editor;
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const auto file = test.assets / "tree.gltf";
        editor_test::write_file_with_folders(
          file, R"({"asset":{"version":"2.0"},"materials":[{"name":"Bark"},{"name":"Leaf"}]})"
        );
        (void) editor.ok("asset.import", core::json::object({{"source", "tree.gltf"}}));
        const auto model = database.find_by_path("assets://tree.gltf");
        const auto bark = database.find_by_path("assets://tree.gltf#material/0");
        const auto leaf = database.find_by_path("assets://tree.gltf#material/1");
        REQUIRE(model.has_value());
        REQUIRE(bark.has_value());
        REQUIRE(leaf.has_value());
        const auto keeper = test.keeper(bark->to_string());
        const auto kept = editor_test::read_text_file(keeper);
        const auto materials = core::json::array({bark->to_string(), leaf->to_string()});
        (void) editor.ok("component.add", core::json::object({
          {"entity", editor.create_entity("Tree")}, {"type", "mesh_renderer"},
          {"value", core::json::object({{"materials", materials}})}
        }));
        const auto scene = editor.serialised_scene();
        REQUIRE(std::filesystem::remove(file));
        const auto clear = [](const core::uuid &part) {
            return core::json::object({{"asset", part.to_string()}, {"action", "clear"}});
        };
        const auto request = core::json::object({
          {"asset", "assets://tree.gltf"}, {"force", true}, {"dryRun", true},
          {"resolutions", core::json::array({clear(*bark), clear(*leaf)})}
        });
        const std::vector<std::string> dead = {std::string(KEEPER)};
        const auto preview = editor.ok("asset.delete", request);
        const auto rows = preview.root()["referenceRows"];
        REQUIRE(rows.size() == 2);
        CHECK(texts(rows[0]["deadLinks"]) == dead);
        CHECK(rows[1]["deadLinks"].size() == 0);
        const auto done = editor.ok("asset.delete", test.confirm(request));
        CHECK(texts(done.root()["brokenReferences"]) == dead);
        for (const auto &id : {*model, *bark, *leaf}) {
            CHECK_FALSE(database.contains(id));
        }
        const auto cleared = editor.serialised_scene();
        CHECK(cleared.find(bark->to_string()) == std::string::npos);
        CHECK(cleared.find(leaf->to_string()) == std::string::npos);
        CHECK(editor_test::read_text_file(keeper) == kept);
        // One step for both parts.
        (void) editor.ok("history.undo");
        CHECK(editor.serialised_scene() == scene);
        for (const auto &id : {*model, *bark, *leaf}) {
            CHECK(database.contains(id));
        }
    }

    TEST_CASE("asset.delete - with force the open scene closes when its missing file goes, and Undo leaves it closed") {
        resolution_fixture test;
        auto &editor = test.editor;
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        (void) editor.ok("scene.save");
        const auto id = database.find_by_path(editor_test::TEST_SCENE);
        REQUIRE(id.has_value());
        const auto keeper = test.keeper(id->to_string());
        const auto kept = editor_test::read_text_file(keeper);
        (void) editor.ok("scene.save");
        REQUIRE(std::filesystem::remove(editor_test::test_scene_file(editor)));
        const auto clear = core::json::object({{"asset", id->to_string()}, {"action", "clear"}});
        const auto request = core::json::object({
          {"asset", id->to_string()}, {"closeOpenScene", true}, {"force", true}, {"dryRun", true},
          {"resolutions", core::json::array({clear})}
        });
        const auto done = editor.ok("asset.delete", test.confirm(request));
        CHECK(texts(done.root()["brokenReferences"]) == std::vector<std::string>{std::string(KEEPER)});
        CHECK(done.root()["closedScene"].as_bool());
        CHECK_FALSE(editor.context().has_scene());
        CHECK_FALSE(database.contains(*id));
        CHECK(editor_test::read_text_file(keeper) == kept);
        (void) editor.ok("history.undo");
        CHECK(database.find_by_path(editor_test::TEST_SCENE) == id);
        CHECK_FALSE(editor.context().has_scene());
    }

    TEST_CASE("asset.delete - a file that can't be written keeps every reference, and the same answer works later") {
        resolution_fixture test;
        auto &editor = test.editor;
        for (const std::string_view name : {"early.cmat", "locked/paint.cmat"}) {
            editor_test::write_file_with_folders(test.assets / name, test.material());
            (void) editor.ok("asset.import", core::json::object({{"source", name}}));
        }
        REQUIRE(std::filesystem::remove(test.assets / "box/sky.png"));
        auto request = test.ask("clear");
        request.set("force", true);
        request = test.confirm(request);
        const auto before = editor_test::capture_snapshot(editor);
        {
            const editor_test::replace_blocker hold(test.assets / "locked/paint.cmat");
            if (!hold.active()) {
                return;
            }
            // The other material is written first, so it has to get its reference back.
            const auto refused = editor.send("asset.delete", request);
            REQUIRE_FALSE(refused.ok);
            CHECK(refused.errorCode == protocol_error_code::IO_ERROR);
        }
        CHECK(editor_test::capture_snapshot(editor) == before);
        (void) editor.ok("asset.delete", request);
        CHECK(test.current().empty());
        for (const std::string_view name : {"early.cmat", "locked/paint.cmat"}) {
            CHECK(editor_test::read_text_file(test.assets / name).find(test.sky) == std::string::npos);
        }
    }

    TEST_CASE("asset.delete - without force a missing file stays while a place that can't be cleared names it") {
        resolution_fixture test;
        auto &editor = test.editor;
        (void) test.keeper(test.sky);
        REQUIRE(std::filesystem::remove(test.assets / "box/sky.png"));
        const auto before = editor_test::capture_snapshot(editor);
        auto request = test.ask("clear");
        request.set("dryRun", false);
        const auto refused = editor.send("asset.delete", request);
        REQUIRE_FALSE(refused.ok);
        CHECK(refused.errorCode == protocol_error_code::INVALID_ARGS);
        const auto details = refused.errorDetails.root();
        CHECK(details["missingSource"].as_bool());
        CHECK(details["path"].as_string() == SKY);
        // The sprite in the open scene uses it too, but that place can be cleared.
        CHECK(details["count"].as_u64() == 1);
        CHECK(texts(details["references"]) == std::vector<std::string>{std::string(KEEPER)});
        CHECK(editor_test::capture_snapshot(editor) == before);
        const auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        CHECK(database.find_by_path(SKY).has_value());
    }

    TEST_CASE("asset.delete - force never takes a file that is there while a place can't be cleared") {
        resolution_fixture test;
        auto &editor = test.editor;
        (void) test.keeper(test.sky);
        const auto file = test.assets / "box/sky.png";
        const auto before = editor_test::capture_snapshot(editor);
        const auto preview = editor.ok("asset.delete", test.ask(""));
        REQUIRE(preview.root()["referenceRows"].size() == 1);
        CHECK(preview.root()["referenceRows"][0]["deadLinks"].size() == 0);
        auto request = test.ask("clear");
        request.set("force", true);
        SUBCASE("it was there all along") {
            request.set("dryRun", false);
        }
        SUBCASE("it came back after the person agreed") {
            const auto bytes = editor_test::read_text_file(file);
            REQUIRE(std::filesystem::remove(file));
            request = test.confirm(request);
            editor_test::write_file_with_folders(file, bytes);
        }
        const auto refused = editor.send("asset.delete", request);
        REQUIRE_FALSE(refused.ok);
        CHECK_FALSE(refused.errorDetails.root()["missingSource"].as_bool(true));
        CHECK(editor_test::capture_snapshot(editor) == before);
        const auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        CHECK(database.find_by_path(SKY).has_value());
    }

    TEST_CASE("asset.delete - force never takes the file of another asset that has the missing one's name") {
        resolution_fixture test;
        auto &editor = test.editor;
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const auto lost = core::uuid::parse(test.sky);
        REQUIRE(lost.has_value());
        REQUIRE(std::filesystem::remove(test.assets / "box/sky.png.meta"));
        CONJURE_REQUIRE_OK(database.scan());
        const auto owner = database.find_by_path(SKY);
        REQUIRE(owner.has_value());
        REQUIRE(owner != lost);
        REQUIRE(database.is_shadowed(*lost));
        const auto before = editor_test::capture_snapshot(editor);
        auto request = test.ask("clear");
        request.set("force", true);
        REQUIRE_FALSE(editor.send("asset.delete", test.confirm(request)).ok);
        CHECK(editor_test::capture_snapshot(editor) == before);
        CHECK(database.find_by_path(SKY) == owner);
        CHECK(database.contains(*lost));
    }

    TEST_CASE("asset.delete_folder - force leaves no dead links for a file of the folder that is missing") {
        resolution_fixture test;
        auto &editor = test.editor;
        (void) test.keeper(test.sky);
        editor_test::write_file_with_folders(test.assets / "box/extra.txt", "extra");
        REQUIRE(std::filesystem::remove(test.assets / "box/sky.png"));
        const auto before = editor_test::capture_snapshot(editor);
        const auto preview = editor.ok("asset.delete_folder", test.ask("", "", true));
        REQUIRE(preview.root()["referenceRows"].size() == 1);
        CHECK(preview.root()["referenceRows"][0]["deadLinks"].size() == 0);
        auto request = test.ask("clear", "", true);
        request.set("force", true);
        request.set("dryRun", false);
        const auto refused = editor.send("asset.delete_folder", request);
        REQUIRE_FALSE(refused.ok);
        CHECK(texts(refused.errorDetails.root()["references"]) == std::vector<std::string>{std::string(KEEPER)});
        CHECK(editor_test::capture_snapshot(editor) == before);
    }

    TEST_CASE("asset.delete - a file that only missing files use goes without a question, and Undo brings it back") {
        resolution_fixture test;
        auto &editor = test.editor;
        std::string user = "tree.gltf";
        std::string source(TREE);
        SUBCASE("a material") {
            user = "paint.cmat";
            source = test.material();
        }
        SUBCASE("a model with it as a texture") {}
        SUBCASE("a model that spells it in another letter case") {
            if (!std::filesystem::exists(test.assets / "Box/Sky.png")) {
                MESSAGE("This volume tells letter case apart, so the model would name another file.");
                return;
            }
            source.replace(source.find("box/sky.png"), std::string_view("box/sky.png").size(), "Box/Sky.png");
        }
        test.only_user(user, source);
        REQUIRE(editor.ok("asset.delete", test.ask("")).root()["referenceRows"].size() == 1);
        REQUIRE(std::filesystem::remove(test.assets / user));
        const auto preview = editor.ok("asset.delete", test.ask(""));
        CHECK(preview.root()["referenceRows"].size() == 0);
        CHECK(preview.root()["ready"].as_bool());

        const auto file = test.assets / "box/sky.png";
        const auto bytes = editor_test::read_text_file(file);
        (void) editor.ok("asset.delete", test.confirm(test.ask("")));
        CHECK_FALSE(std::filesystem::exists(file));
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(file) == bytes);
        const auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        CHECK(database.find_by_path(SKY) == core::uuid::parse(test.sky));
    }

    TEST_CASE("asset.delete - a missing file that only a missing material uses goes without force") {
        resolution_fixture test;
        auto &editor = test.editor;
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const auto id = core::uuid::parse(test.sky);
        REQUIRE(id.has_value());
        test.only_user("paint.cmat", test.material());
        const auto paint = database.find_by_path("assets://paint.cmat");
        REQUIRE(paint.has_value());
        // The open scene uses the material, and only through it the texture.
        (void) editor.ok("component.add", core::json::object({
          {"entity", test.sprite}, {"type", "mesh_renderer"},
          {"value", core::json::object({{"materials", core::json::array({paint->to_string()})}})}
        }));
        (void) editor.ok("scene.save");
        const auto request = core::json::object({{"asset", test.sky}});
        REQUIRE(std::filesystem::remove(test.assets / "box/sky.png"));
        CONJURE_REQUIRE_OK(database.mark_source_missing(*id));
        // While the material is there, the scene still gets the texture through it.
        CHECK_FALSE(editor.send("asset.delete", request).ok);
        REQUIRE(database.contains(*id));

        REQUIRE(std::filesystem::remove(test.assets / "paint.cmat"));
        const auto preview = editor.ok("asset.delete", test.ask(""));
        CHECK(preview.root()["referenceRows"].size() == 0);
        (void) editor.ok("asset.delete", request);
        CHECK_FALSE(database.contains(*id));
        (void) editor.ok("history.undo");
        CHECK(database.find_by_path(SKY) == id);
    }

    TEST_CASE("asset.delete - a missing file that only a missing model uses goes without force") {
        resolution_fixture test;
        auto &editor = test.editor;
        auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const auto id = core::uuid::parse(test.sky);
        REQUIRE(id.has_value());
        test.only_user("tree.gltf", TREE);
        REQUIRE(std::filesystem::remove(test.assets / "box/sky.png"));
        CONJURE_REQUIRE_OK(database.mark_source_missing(*id));
        REQUIRE(editor.ok("asset.delete", test.ask("")).root()["referenceRows"].size() == 1);
        REQUIRE(std::filesystem::remove(test.assets / "tree.gltf"));
        const auto preview = editor.ok("asset.delete", test.ask(""));
        CHECK(preview.root()["referenceRows"].size() == 0);
        (void) editor.ok("asset.delete", core::json::object({{"asset", test.sky}}));
        CHECK_FALSE(database.contains(*id));
        (void) editor.ok("history.undo");
        CHECK(database.find_by_path(SKY) == id);
    }

    TEST_CASE("asset.delete_folder - a missing file outside uses nothing in the folder") {
        resolution_fixture test;
        auto &editor = test.editor;
        std::string user = "tree.gltf";
        SUBCASE("a material") {
            user = "paint.cmat";
            test.only_user(user, test.material());
        }
        SUBCASE("a model with a texture in the folder") {
            test.only_user(user, TREE);
        }
        auto request = core::json::object({{"path", "assets://box"}, {"dryRun", true}});
        REQUIRE(editor.ok("asset.delete_folder", request).root()["usedCount"].as_u64() == 1);
        REQUIRE(std::filesystem::remove(test.assets / user));
        const auto preview = editor.ok("asset.delete_folder", request);
        CHECK(preview.root()["usedCount"].as_u64() == 0);
        request.set("expected", preview.root()["expected"]);
        request.set("dryRun", false);
        (void) editor.ok("asset.delete_folder", request);
        CHECK_FALSE(std::filesystem::exists(test.assets / "box"));
        (void) editor.ok("history.undo");
        CHECK(std::filesystem::exists(test.assets / "box/sky.png"));
    }

    TEST_CASE("asset.delete - the open scene uses its assets also after its own file is gone") {
        resolution_fixture test;
        auto &editor = test.editor;
        (void) editor.ok("scene.save");
        REQUIRE_FALSE(editor.context().scene_dirty());
        REQUIRE(std::filesystem::remove(editor_test::test_scene_file(editor)));
        SUBCASE("a missing file stays in the list") {
            auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
            const auto id = core::uuid::parse(test.sky);
            REQUIRE(id.has_value());
            REQUIRE(std::filesystem::remove(test.assets / "box/sky.png"));
            CONJURE_REQUIRE_OK(database.mark_source_missing(*id));
            const auto refused = editor.send("asset.delete", core::json::object({{"asset", test.sky}}));
            REQUIRE_FALSE(refused.ok);
            CHECK(refused.errorDetails.root()["references"][0].as_string() == editor_test::TEST_SCENE);
            CHECK(database.contains(*id));
        }
        SUBCASE("a folder stays") {
            const auto refused = editor.send("asset.delete_folder", core::json::object({{"path", "assets://box"}}));
            REQUIRE_FALSE(refused.ok);
            CHECK(refused.errorDetails.root()["usedCount"].as_u64() == 1);
            CHECK(std::filesystem::exists(test.assets / "box/sky.png"));
        }
    }

    TEST_CASE("asset.delete_folder - a newly saved scene has stopped using all ten selected pictures") {
        resolution_fixture test;
        auto &editor = test.editor;
        std::vector<std::string> entities = {test.sprite};
        std::vector<std::string> pictures = {test.sky};
        for (usize i = 1; i < 10; ++i) {
            pictures.push_back(test.texture(std::format("box/picture{}.png", i)));
            entities.push_back(editor.create_entity(std::format("Picture {}", i)));
            test.show(entities.back(), pictures.back());
        }
        (void) editor.ok("scene.save");
        for (const auto &entity : entities) {
            (void) editor.ok("component.remove", core::json::object({{"entity", entity}, {"type", "sprite"}}));
        }
        (void) editor.ok("scene.save");

        // The second save replaced the file. Its first import still names all the pictures.
        const auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const auto scene = database.find_by_path(editor_test::TEST_SCENE);
        REQUIRE(scene.has_value());
        const auto before = database.dependencies_of(*scene);
        const auto saved = editor_test::read_text_file(editor_test::test_scene_file(editor));
        for (const auto &picture : pictures) {
            REQUIRE(std::ranges::any_of(before, [&](const auto &id) { return id.to_string() == picture; }));
            REQUIRE(saved.find(picture) == std::string::npos);
        }
        const auto preview = editor.ok("asset.delete_folder", test.ask("", "", true));
        CHECK(preview.root()["deleteCount"].as_u64() == 10);
        CHECK(preview.root()["referenceRows"].size() == 0);
        CHECK(preview.root()["ready"].as_bool());
    }

    TEST_CASE("asset.delete - a picture name on an entity does not bring a removed scene reference back") {
        resolution_fixture test;
        auto &editor = test.editor;
        test.sky = test.texture("sea.png");
        const auto sea = editor.create_entity("sea.png");
        test.show(sea, test.sky);
        (void) editor.ok("scene.save");
        (void) editor.ok("component.remove", core::json::object({{"entity", sea}, {"type", "sprite"}}));
        (void) editor.ok("scene.save");
        const auto &database = CONJURE_REQUIRE_NOT_NULL(editor.context().asset_database());
        const auto scene = database.find_by_path(editor_test::TEST_SCENE);
        REQUIRE(scene.has_value());
        const auto before = database.dependencies_of(*scene);
        REQUIRE(std::ranges::any_of(before, [&](const auto &id) { return id.to_string() == test.sky; }));
        const auto saved = editor_test::read_text_file(editor_test::test_scene_file(editor));
        REQUIRE(saved.find("sea.png") != std::string::npos);
        REQUIRE(saved.find(test.sky) == std::string::npos);
        const auto preview = editor.ok("asset.delete", test.ask(""));
        CHECK(preview.root()["referenceRows"].size() == 0);
        CHECK(preview.root()["ready"].as_bool());
    }

    TEST_CASE("asset.delete - an escaped path in a damaged scene still counts in another letter case") {
        resolution_fixture test;
        auto &editor = test.editor;
        (void) editor.ok("component.remove", core::json::object({{"entity", test.sprite}, {"type", "sprite"}}));
        (void) editor.ok("scene.save");
        const auto file = editor_test::test_scene_file(editor);
        const std::string broken = R"({"name":"BOX\/SKY.PNG")";
        editor_test::write_file_with_folders(file, broken);
        const auto preview = editor.ok("asset.delete", test.ask(""));
        const auto rows = preview.root()["referenceRows"];
        REQUIRE(rows.size() == 1);
        CHECK(rows[0]["skipped"].size() == 1);
        CHECK(rows[0]["reason"].as_string().find("may use it") != std::string_view::npos);
        CHECK_FALSE(rows[0]["canReplace"].as_bool(true));
        CHECK(editor_test::read_text_file(file) == broken);
    }

    TEST_CASE("asset.delete - a scene saved without the reference is no user, whatever its last import noted") {
        resolution_fixture test;
        auto &editor = test.editor;
        (void) editor.ok("scene.save");
        (void) editor.ok("component.remove", core::json::object({{"entity", test.sprite}, {"type", "sprite"}}));
        (void) editor.ok("scene.save");
        const auto preview = editor.ok("asset.delete", test.ask(""));
        CHECK(preview.root()["referenceRows"].size() == 0);
        CHECK(preview.root()["ready"].as_bool());
        (void) editor.ok("asset.delete", test.confirm(test.ask("")));
        CHECK_FALSE(std::filesystem::exists(test.assets / "box/sky.png"));
        (void) editor.ok("history.undo");
        CHECK(std::filesystem::exists(test.assets / "box/sky.png"));
    }
}
