#include "conjure/testing/doctest.h"

#include "editor_test_support.h"

#include "conjure/testing/folder_link.h"
#include "conjure/testing/temp_directory.h"
#include "conjure/testing/test_assets.h"

#include "editor/core/script_move.h"

#include "conjure/assets/asset_database.h"
#include "conjure/core/json/document.h"
#include "conjure/core/platform_detect.h"
#include "conjure/core/string_utils.h"
#include "conjure/editor/undo_stack.h"
#include "conjure/engine/export.h"
#include "conjure/engine/project.h"
#include "conjure/engine/project_scripts.h"

#include <filesystem>
#include <format>
#include <fstream>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#if CONJURE_PLATFORM_WINDOWS
    #include <share.h>
#endif

// Scripts of a project made before they lay in the assets folder: script_move.h, project.move_scripts, its undo, and
// who is asked. The window's question is tested with the workspace (ui/test_editor_workspace.cpp).

using namespace conjure;
using namespace conjure::editor;

namespace {
    constexpr std::string_view SWING = "namespace Game;\n\npublic class Swing {}\n";
    constexpr std::string_view SLIME = "namespace Game.Enemies;\n\npublic class Slime {}\n";

    void write_file(const std::filesystem::path &path, std::string_view text) {
        std::error_code ignored = {};
        std::filesystem::create_directories(path.parent_path(), ignored);
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        REQUIRE(output.is_open());
        output << text;
    }

    [[nodiscard]] std::string old_project_text() {
        return editor_test::read_text_file(testing::repo_asset("legacy/pre_ui_scripts/Game.csproj"));
    }

    /// <summary>
    /// What an earlier editor left: two scripts, one in a subfolder, their Game.csproj and what a build wrote.
    /// </summary>
    void write_old_project(const std::filesystem::path &root) {
        write_file(root / "scripts" / "Swing.cs", SWING);
        write_file(root / "scripts" / "enemies" / "Slime.cs", SLIME);
        write_file(root / "scripts" / "Game.csproj", old_project_text());
        write_file(root / "scripts" / "bin" / "Debug" / "Game.dll", "built");
        write_file(root / "scripts" / "obj" / "Debug" / "Game.AssemblyInfo.cs", "// generated");
    }

    /// <summary>
    /// The bytes of every file below 'root' but the editor's own in .conjure, by relative path. Unlike
    /// project_file_snapshot() it takes project.json as it is on disk.
    /// </summary>
    [[nodiscard]] std::map<std::string, std::string> exact_files(const std::filesystem::path &root) {
        std::map<std::string, std::string> files = {};
        for (const auto &entry : std::filesystem::recursive_directory_iterator(root)) {
            const std::string name = entry.path().lexically_relative(root).generic_string();
            if (entry.is_regular_file() && !name.starts_with(".conjure/")) {
                files.emplace(name, editor_test::read_text_file(entry.path()));
            }
        }
        return files;
    }

    [[nodiscard]] script_move_folders folders_of(const std::filesystem::path &root) {
        return {.root = root, .assets = root / "assets", .assetsFolder = "assets"};
    }

    [[nodiscard]] std::optional<script_move_offer> offer_of(const std::filesystem::path &root) {
        core::result<std::optional<script_move_offer>> offer = find_script_move(folders_of(root));
        CONJURE_REQUIRE_OK(offer);
        return std::move(offer).value();
    }

    /// <summary>
    /// Why the plan of a move is refused; empty when it is not.
    /// </summary>
    [[nodiscard]] std::string refusal_of(const std::filesystem::path &root) {
        const core::result<script_move_plan> plan = plan_script_move(folders_of(root));
        return plan.has_value() ? std::string() : std::string(plan.get_error().message());
    }

    [[nodiscard]] std::string notes_of(const std::filesystem::path &root) {
        const core::result<script_move_plan> plan = plan_script_move(folders_of(root));
        CONJURE_REQUIRE_OK(plan);
        std::string text = {};
        for (const script_move_note &note : plan.value().notes) {
            text += (note.needsLook ? "! " : "- ") + note.text + "\n";
        }
        return text;
    }

    [[nodiscard]] usize count_of(std::string_view text, std::string_view part) {
        usize count = 0;
        for (usize at = text.find(part); at != std::string_view::npos; at = text.find(part, at + part.size())) {
            ++count;
        }
        return count;
    }

    [[nodiscard]] std::optional<std::string> uuid_of(editor_test::headless_editor &editor, std::string_view assetPath) {
        const assets::asset_database *database = editor.context().asset_database();
        REQUIRE(database != nullptr);
        const std::optional<assets::asset_id> id = database->find_by_path(assetPath);
        return id.has_value() ? std::optional(id->to_string()) : std::nullopt;
    }

    [[nodiscard]] std::string text_of(const core::json::value &list) {
        std::string text = {};
        for (const core::json::value item : list) {
            text += std::string(item.as_string()) + "\n";
        }
        return text;
    }
}

TEST_SUITE("editor/script_move") {

    /*-----------------------------------------------------------------------*/
    // What there is to move

    TEST_CASE("find_script_move - names the scripts and the Game.csproj outside the assets") {
        const testing::temp_directory directory("script_move");
        const std::filesystem::path root = directory.path();
        std::filesystem::create_directories(root / "assets");
        SUBCASE("an old project, without what its builds wrote") {
            write_old_project(root);
            const std::optional<script_move_offer> offer = offer_of(root);
            REQUIRE(offer.has_value());
            CHECK(offer->files == std::vector<std::string>{
              "scripts/Swing.cs", "scripts/enemies/Slime.cs", "scripts/Game.csproj",
            });
            CHECK(offer->scripts == 2);
            const script_move_question question = ask_script_move(*offer, "assets");
            CHECK(question.title == "Move the scripts into assets?");
            CHECK(question.text ==
                  "Conjure only uses scripts in the assets folder. This project has 2 scripts in 'scripts'. They move "
                  "to assets/scripts, and Game.csproj moves to the project folder. Undo takes the move back.");
            CHECK(question.confirm == "Move to assets/scripts");
        }
        SUBCASE("one script and no Game.csproj") {
            write_file(root / "scripts" / "Swing.cs", SWING);
            const std::optional<script_move_offer> offer = offer_of(root);
            REQUIRE(offer.has_value());
            CHECK(ask_script_move(*offer, "assets").text ==
                  "Conjure only uses scripts in the assets folder. This project has 1 script in 'scripts'. It moves to "
                  "assets/scripts. Undo takes the move back.");
        }
        SUBCASE("the whole folder dragged into the assets") {
            write_file(root / "assets" / "scripts" / "Swing.cs", SWING);
            write_file(root / "assets" / "scripts" / "Game.csproj", old_project_text());
            const std::optional<script_move_offer> offer = offer_of(root);
            REQUIRE(offer.has_value());
            CHECK(offer->files == std::vector<std::string>{"assets/scripts/Game.csproj"});
            CHECK(offer->scripts == 0);
            const script_move_question question = ask_script_move(*offer, "assets");
            CHECK(question.title == "Move Game.csproj to the project folder?");
            CHECK(question.text ==
                  "Conjure only uses a Game.csproj in the project folder. This project has its Game.csproj in "
                  "'assets/scripts'. Undo takes the move back.");
        }
        SUBCASE("scripts in the assets are where they belong") {
            write_file(root / "assets" / "scripts" / "Swing.cs", SWING);
            write_file(root / "Game.csproj", engine::game_project_text("assets"));
            CHECK_FALSE(offer_of(root).has_value());
        }
        SUBCASE("a folder scripts that is the assets folder itself") {
            write_file(root / "scripts" / "Swing.cs", SWING);
            const script_move_folders folders = {
              .root = root, .assets = root / "scripts", .assetsFolder = "scripts",
            };
            const core::result<std::optional<script_move_offer>> offer = find_script_move(folders);
            CONJURE_REQUIRE_OK(offer);
            CHECK_FALSE(offer.value().has_value());
        }
        SUBCASE("only a build's own files are left") {
            write_file(root / "scripts" / "obj" / "Debug" / "Game.AssemblyInfo.cs", "// generated");
            CHECK_FALSE(offer_of(root).has_value());
        }
    }

    /*-----------------------------------------------------------------------*/
    // Game.csproj

    TEST_CASE("move_game_project_text - replaces what the editor wrote and nothing else") {
        SUBCASE("the untouched file of an earlier editor") {
            const core::result<moved_game_project> moved =
              move_game_project_text(old_project_text(), "assets", "scripts/Game.csproj");
            CONJURE_REQUIRE_OK(moved);
            const std::string &text = moved.value().text;
            CHECK(count_of(text, "<Compile Include=\"assets/**/*.cs\"") == 1);
            CHECK(count_of(text, "<Compile ") == 1);
            CHECK(count_of(text, "<EnableDefaultItems>false</EnableDefaultItems>") == 1);
            CHECK(count_of(text, "EnableDefaultCompileItems") == 0);
            CHECK(count_of(text, "<Import Project=\".conjure/scripts/Conjure.props\"") == 1);
            CHECK(text.find("<Import ") < text.find("<PropertyGroup>"));
            CHECK_MESSAGE(text.find("scripts/Game.csproj") == std::string::npos, "the comment names the old folder");
            CHECK(moved.value().relativePaths.empty());
            // A second move of the same text, after one that was cut off, changes nothing more.
            const core::result<moved_game_project> again = move_game_project_text(text, "assets", "Game.csproj");
            CONJURE_REQUIRE_OK(again);
            CHECK(again.value().text == text);
        }
        SUBCASE("a person's additions stay byte for byte, their line ends too") {
            constexpr std::string_view OLD =
              "<Project Sdk=\"Microsoft.NET.Sdk\">\r\n"
              "  <!-- mine: <Compile Include=\"no.cs\" /> -->\r\n"
              "\t<PropertyGroup Condition=\"'$(X)' > '1'\">\r\n"
              "    <EnableDefaultCompileItems>false</EnableDefaultCompileItems>\r\n"
              "    <NoWarn>CS0649</NoWarn>\r\n"
              "  </PropertyGroup>\r\n"
              "  <ItemGroup>\r\n"
              "    <Compile Include=\"**/*.cs\" />\r\n"
              "    <PackageReference Include=\"Newtonsoft.Json\" Version=\"13.0.3\" />\r\n"
              "    <Reference Include=\"Tool\"><HintPath>../libs/Tool.dll</HintPath></Reference>\r\n"
              "    <Reference Include=\"Managed\"><HintPath>$(ConjureManagedDir)/a.dll</HintPath></Reference>\r\n"
              "    <None Include=\"data.json\" />\r\n"
              "  </ItemGroup>\r\n"
              "</Project>";
            constexpr std::string_view MOVED =
              "<Project Sdk=\"Microsoft.NET.Sdk\">\r\n"
              "  <!-- mine: <Compile Include=\"no.cs\" /> -->\r\n"
              "\t<Import Project=\".conjure/scripts/Conjure.props\" "
              "Condition=\"Exists('.conjure/scripts/Conjure.props')\" />\r\n"
              "\t<PropertyGroup Condition=\"'$(X)' > '1'\">\r\n"
              "    <EnableDefaultItems>false</EnableDefaultItems>\r\n"
              "    <NoWarn>CS0649</NoWarn>\r\n"
              "  </PropertyGroup>\r\n"
              "  <ItemGroup>\r\n"
              "    <Compile Include=\"assets/**/*.cs\" Exclude=\"assets/**/bin/**;assets/**/obj/**\" />\r\n"
              "    <PackageReference Include=\"Newtonsoft.Json\" Version=\"13.0.3\" />\r\n"
              "    <Reference Include=\"Tool\"><HintPath>../libs/Tool.dll</HintPath></Reference>\r\n"
              "    <Reference Include=\"Managed\"><HintPath>$(ConjureManagedDir)/a.dll</HintPath></Reference>\r\n"
              "    <None Include=\"data.json\" />\r\n"
              "  </ItemGroup>\r\n"
              "</Project>";
            const core::result<moved_game_project> moved = move_game_project_text(OLD, "assets", "scripts/Game.csproj");
            CONJURE_REQUIRE_OK(moved);
            CHECK(moved.value().text == MOVED);
            CHECK(moved.value().relativePaths == std::vector<std::string>{"../libs/Tool.dll", "data.json"});
        }
        SUBCASE("a path from the project file's own folder is relative, any other property is not") {
            const core::result<moved_game_project> moved = move_game_project_text(
              "<Project Sdk=\"Microsoft.NET.Sdk\">\n"
              "  <Import Project=\"$(MSBuildThisFileDirectory)../common.props\" />\n"
              "  <ItemGroup>\n"
              "    <Reference Include=\"A\"><HintPath>$(msbuildprojectdirectory)/../a.dll</HintPath></Reference>\n"
              "    <Reference Include=\"B\"><HintPath>$(ProjectDir)b.dll</HintPath></Reference>\n"
              "    <Reference Include=\"C\"><HintPath>$(ConjureManagedDir)/c.dll</HintPath></Reference>\n"
              "  </ItemGroup>\n"
              "</Project>\n",
              "assets",
              "scripts/Game.csproj"
            );
            CONJURE_REQUIRE_OK(moved);
            CHECK(moved.value().relativePaths == std::vector<std::string>{
              "$(MSBuildThisFileDirectory)../common.props", "$(msbuildprojectdirectory)/../a.dll", "$(ProjectDir)b.dll",
            });
        }
        SUBCASE("a file in UTF-16 is refused with what to do about it") {
            for (const std::string_view mark : {"\xFF\xFE", "\xFE\xFF"}) {
                const core::result<moved_game_project> moved =
                  move_game_project_text(std::string(mark) + "<Project>", "assets", "scripts/Game.csproj");
                REQUIRE_FALSE(moved.has_value());
                CHECK(moved.get_error().message() ==
                      "scripts/Game.csproj is saved as UTF-16. Save it as UTF-8 and try again.");
            }
        }
        SUBCASE("a file that relied on the SDK's own glob gets the line and the switch") {
            const core::result<moved_game_project> moved = move_game_project_text(
              "<Project Sdk=\"Microsoft.NET.Sdk\">\n  <PropertyGroup />\n</Project>\n",
              "assets",
              "scripts/Game.csproj"
            );
            CONJURE_REQUIRE_OK(moved);
            CHECK(moved.value().text.ends_with(
              "  <PropertyGroup>\n    <EnableDefaultItems>false</EnableDefaultItems>\n  </PropertyGroup>\n"
              "  <ItemGroup>\n"
              "    <Compile Include=\"assets/**/*.cs\" Exclude=\"assets/**/bin/**;assets/**/obj/**\" />\n"
              "  </ItemGroup>\n</Project>\n"
            ));
        }
        SUBCASE("Compile lines of a person's own are refused") {
            for (const std::string_view line : {
              "<Compile Include=\"Swing.cs\" />",
              "<Compile Include=\"**/*.cs\" Exclude=\"bin/**;obj/**;old/**\" />",
              "<Compile Remove=\"old/**\" />",
              "<Compile Include=\"**/*.cs\"><Link>x</Link></Compile>",
            }) {
                CAPTURE(line);
                const core::result<moved_game_project> moved = move_game_project_text(
                  std::format("<Project>\n  <ItemGroup>{}</ItemGroup>\n</Project>\n", line),
                  "assets",
                  "scripts/Game.csproj"
                );
                REQUIRE_FALSE(moved.has_value());
                CHECK(moved.get_error().message() ==
                      "scripts/Game.csproj has its own Compile lines, so Conjure can't move it. Remove them and try "
                      "again.");
            }
        }
        SUBCASE("a damaged file is refused") {
            for (const std::string_view text : {"", "nothing", "<Project>", "<Project><A></Project>", "<Project"}) {
                CAPTURE(text);
                CHECK_FALSE(move_game_project_text(text, "assets", "scripts/Game.csproj").has_value());
            }
        }
    }

    /*-----------------------------------------------------------------------*/
    // The move and its undo

    TEST_CASE("project.move_scripts - an old project's scripts become assets and undo puts every byte back") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path root = editor.project_directory();
        write_old_project(root);
        const std::map<std::string, std::string> before = exact_files(root);
        const std::string scene = editor.serialised_scene();

        const core::json::document moved = editor.ok("project.move_scripts");
        CHECK(moved.root()["scripts"].as_u64() == 2);
        CHECK(moved.root()["moved"].size() == 3);
        CHECK(text_of(moved.root()["notes"]) ==
              "scripts/bin and scripts/obj aren't used any more. You can delete them.\n");
        const std::map<std::string, std::string> after = exact_files(root);
        CHECK(after.at("assets/scripts/Swing.cs") == SWING);
        CHECK(after.at("assets/scripts/enemies/Slime.cs") == SLIME);
        CHECK(after.contains("assets/scripts/Swing.cs.meta"));
        // With the reference the next build would add.
        const std::string projectText =
          move_game_project_text(old_project_text(), "assets", "scripts/Game.csproj").value().text;
        CHECK(after.at("Game.csproj") ==
              engine::game_project_with_ui_reference(projectText).value().value_or("no reference to add"));
        CHECK_FALSE(after.contains("scripts/Swing.cs"));
        CHECK_FALSE(after.contains("scripts/Game.csproj"));
        CHECK_FALSE(std::filesystem::exists(root / "scripts" / "enemies"));
        CHECK(after.contains("scripts/bin/Debug/Game.dll"));
        CHECK(editor.serialised_scene() == scene);
        CHECK(editor.ok("script.list").root()["scripts"].size() == 2);
        const std::optional<std::string> uuid = uuid_of(editor, "assets://scripts/Swing.cs");
        REQUIRE(uuid.has_value());

        (void) editor.ok("history.undo");
        CHECK(exact_files(root) == before);
        CHECK_FALSE(std::filesystem::exists(root / "assets" / "scripts" / "enemies"));
        CHECK_FALSE(uuid_of(editor, "assets://scripts/Swing.cs").has_value());

        // Done again, it is the same asset: whatever names the script by its uuid still finds it.
        (void) editor.ok("history.redo");
        CHECK(exact_files(root) == after);
        CHECK(uuid_of(editor, "assets://scripts/Swing.cs") == uuid);
        (void) editor.ok("history.undo");
        CHECK(exact_files(root) == before);
    }

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("project.move_scripts - undo puts every byte back after the scripts were compiled") {
        // The window compiles at once, and a compile adds what an old Game.csproj has not got.
        editor_test::headless_editor editor = {};
        editor.context().set_dotnet_executable(editor_test::missing_dotnet_executable());
        const std::filesystem::path root = editor.project_directory();
        write_old_project(root);
        const std::map<std::string, std::string> before = exact_files(root);
        (void) editor.ok("project.move_scripts");
        const std::map<std::string, std::string> after = exact_files(root);
        CHECK(editor.fail("script.compile") == protocol_error_code::NOT_AVAILABLE);
        CHECK(exact_files(root) == after);
        (void) editor.ok("history.undo");
        CHECK(exact_files(root) == before);
    }
#endif

    TEST_CASE("project.move_scripts - undo and redo wait for a build however often they are asked") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path root = editor.project_directory();
        (void) editor.create_entity("Earlier");
        write_old_project(root);
        const std::map<std::string, std::string> before = exact_files(root);
        (void) editor.ok("project.move_scripts");
        const std::map<std::string, std::string> after = exact_files(root);
        const usize entries = editor.context().undo().size();
        const auto entities = editor.scene().world().entity_count();
        const auto check_waits = [&](std::string_view command, std::string_view expected) {
            const usize cursor = editor.context().undo().cursor();
            const std::shared_ptr<void> build = std::make_shared<int>(0);
            editor.context().set_script_compile_token(build);
            for (int press = 0; press < 3; ++press) {
                CAPTURE(press);
                const protocol_response refused = editor.send(command);
                REQUIRE_FALSE(refused.ok);
                CHECK(refused.errorCode == protocol_error_code::BUSY);
                CHECK(refused.errorMessage == expected);
                CHECK_FALSE(refused.errorDetails.root().contains("willSkip"));
                CHECK(editor.context().undo().size() == entries);
                CHECK(editor.context().undo().cursor() == cursor);
            }
        };
        check_waits("history.undo", "The scripts are being compiled. Undo again when that is done.");
        CHECK(exact_files(root) == after);
        CHECK(editor.scene().world().entity_count() == entities);
        (void) editor.ok("history.undo");
        CHECK(exact_files(root) == before);

        check_waits("history.redo", "The scripts are being compiled. Redo again when that is done.");
        CHECK(exact_files(root) == before);
        (void) editor.ok("history.redo");
        CHECK(exact_files(root) == after);

        const std::shared_ptr<void> build = std::make_shared<int>(0);
        editor.context().set_script_compile_token(build);
        CHECK(editor.send("project.move_scripts").errorMessage ==
              "The scripts are being compiled. Try again when that is done.");
    }

    TEST_CASE("project.move_scripts - redo repeats the same move or none") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path root = editor.project_directory();
        write_old_project(root);
        (void) editor.ok("project.move_scripts");
        std::string changed = {};
        SUBCASE("a script that is new since the undo") {
            (void) editor.ok("history.undo");
            write_file(root / "scripts" / "New.cs", "// new");
            changed = "scripts/New.cs";
        }
        SUBCASE("a script that was edited since the undo") {
            (void) editor.ok("history.undo");
            write_file(root / "scripts" / "Swing.cs", "// edited");
            changed = "scripts/Swing.cs";
        }
        SUBCASE("a script that is gone since the undo") {
            (void) editor.ok("history.undo");
            std::filesystem::remove(root / "scripts" / "Swing.cs");
            changed = "scripts/Swing.cs";
        }
        SUBCASE("one the undo left in the assets is no change") {
            write_file(root / "assets" / "scripts" / "Swing.cs", "// edited");
            (void) editor.ok("history.undo");
            REQUIRE(std::filesystem::exists(root / "scripts" / "enemies" / "Slime.cs"));
            (void) editor.ok("history.redo");
            CHECK(std::filesystem::exists(root / "assets" / "scripts" / "enemies" / "Slime.cs"));
            CHECK(editor_test::read_text_file(root / "assets" / "scripts" / "Swing.cs") == "// edited");
            return;
        }
        const std::map<std::string, std::string> before = exact_files(root);
        const protocol_response refused = editor.send("history.redo");
        REQUIRE_FALSE(refused.ok);
        CAPTURE(refused.errorMessage);
        CHECK(refused.errorMessage.find(std::format(
          "Nothing was moved: {} changed since the move was undone. Open the project again to move what is there now. "
          "Redo again to skip",
          changed
        )) != std::string::npos);
        CHECK(exact_files(root) == before);
        CHECK(editor.context().undo().size() == 1);
    }

    TEST_CASE("regression - #394 a legacy script move checks the opened assembly before touching any file") {
        editor_test::headless_editor_options options = {};
        options.extraProjectJson = R"("scripting": {"assembly": "scripts/bin/Debug/Game.dll"})";
        editor_test::headless_editor editor(options);
        const auto root = editor.project_directory();
        write_old_project(root);
        const auto path = root / "project.json";
        const auto opened = editor.context().project()->to_json();
        auto changed = opened;
        SUBCASE("an outside assembly") {
            REQUIRE(changed.set_pointer("/scripting/assembly", "scripts/bin/Debug/Other.dll"));
            write_file(path, changed.to_string());
        }
        SUBCASE("renamed settings") {
            std::error_code error = {};
            std::filesystem::rename(path, root / "moved.json", error);
            REQUIRE_FALSE(error);
        }
        SUBCASE("unreadable settings") {
            write_file(path, "<<<<<<< mine");
        }
        SUBCASE("an independent setting survives the move and its undo") {
            REQUIRE(changed.set_pointer("/scripting/tool", "IDE"));
            write_file(path, changed.to_string());
            const auto before = exact_files(root);
            (void) editor.ok("project.move_scripts");
            const auto disk = core::json::document::parse_file(path);
            CONJURE_REQUIRE_OK(disk);
            CHECK(disk.value().root()["scripting"]["tool"].as_string() == "IDE");
            (void) editor.ok("history.undo");
            CHECK(exact_files(root) == before);
            return;
        }
        const auto before = exact_files(root);
        const auto refused = editor.send("project.move_scripts");
        REQUIRE_FALSE(refused.ok);
        CHECK(refused.errorMessage.find("project.json") != std::string::npos);
        CHECK(refused.errorMessage.find("script assembly") != std::string::npos);
        CHECK(refused.errorMessage.find('\n') == std::string::npos);
        CHECK(exact_files(root) == before);
        CHECK_FALSE(std::filesystem::exists(root / "assets" / "scripts"));
        CHECK_FALSE(uuid_of(editor, "assets://scripts/Swing.cs").has_value());
        CHECK(editor.context().project()->to_json() == opened);
        CHECK(editor.context().undo().size() == 0);
    }

    TEST_CASE("project.move_scripts - a redo that project.json refuses stays in the history") {
        editor_test::headless_editor_options options = {};
        options.extraProjectJson = R"("scripting": {"assembly": "scripts/bin/Debug/Game.dll"})";
        editor_test::headless_editor editor(options);
        const std::filesystem::path root = editor.project_directory();
        write_old_project(root);
        (void) editor.ok("project.move_scripts");
        (void) editor.ok("history.undo");
        const std::string settings = editor_test::read_text_file(root / "project.json");
        write_file(root / "project.json", "<<<<<<< a merge that is not finished");
        const std::map<std::string, std::string> before = exact_files(root);
        editor_test::check_step_stays(editor, "history.redo");
        CHECK(exact_files(root) == before);
        write_file(root / "project.json", settings);
        (void) editor.ok("history.redo");
        CHECK(std::filesystem::exists(root / "assets" / "scripts" / "Swing.cs"));
    }

    TEST_CASE("project.move_scripts - a project.json that can't be written refuses the move and says what to do") {
        editor_test::headless_editor_options options = {};
        options.extraProjectJson = R"("scripting": {"assembly": "scripts/bin/Debug/Game.dll"})";
        editor_test::headless_editor editor(options);
        const std::filesystem::path root = editor.project_directory();
        write_old_project(root);
        const std::map<std::string, std::string> before = exact_files(root);
        constexpr std::filesystem::perms WRITE_BITS = std::filesystem::perms::owner_write |
          std::filesystem::perms::group_write | std::filesystem::perms::others_write;
        std::filesystem::permissions(root / "project.json", WRITE_BITS, std::filesystem::perm_options::remove);
        const protocol_response refused = editor.send("project.move_scripts");
        std::filesystem::permissions(root / "project.json", WRITE_BITS, std::filesystem::perm_options::add);
        REQUIRE_FALSE(refused.ok);
        CAPTURE(refused.errorMessage);
        CHECK(refused.errorMessage.starts_with("Nothing was moved: project.json can't be changed ("));
        CHECK(refused.errorMessage.ends_with("). Make it writable and try again."));
        CHECK(exact_files(root) == before);
    }

    TEST_CASE("project.move_scripts - undo doesn't call a script gone that it can't read") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path root = editor.project_directory();
        write_old_project(root);
        (void) editor.ok("project.move_scripts");
        const std::filesystem::path swing = root / "assets" / "scripts" / "Swing.cs";
        {
#if CONJURE_PLATFORM_WINDOWS
            std::ifstream reader = {};
            reader.open(swing.c_str(), std::ios::binary, _SH_DENYRW);
            REQUIRE(reader.is_open());
#else
            std::filesystem::permissions(swing, std::filesystem::perms::none);
            if (std::ifstream(swing).is_open()) {
                MESSAGE("this account reads every file: nothing to check");
                return;
            }
#endif
            (void) editor.ok("history.undo");
        }
#if !CONJURE_PLATFORM_WINDOWS
        std::filesystem::permissions(swing, std::filesystem::perms::owner_all);
#endif
        CHECK(editor.log().contains(core::log_level::WARN, "assets/scripts/Swing.cs isn't moved back: cannot read"));
        CHECK_FALSE(editor.log().contains(core::log_level::WARN, "moved or deleted after the move"));
        CHECK(editor_test::read_text_file(swing) == SWING);
        CHECK(std::filesystem::exists(root / "scripts" / "enemies" / "Slime.cs"));
    }

    TEST_CASE("project.move_scripts - undo leaves a Game.csproj that can't be taken away in one place") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path root = editor.project_directory();
        write_old_project(root);
        (void) editor.ok("project.move_scripts");
        {
            const editor_test::replace_blocker blocker(root / "Game.csproj");
            if (!blocker.active()) {
                return;
            }
            (void) editor.ok("history.undo");
        }
        CHECK(editor.log().contains(core::log_level::WARN, "Game.csproj isn't moved back: "));
        CHECK(std::filesystem::exists(root / "Game.csproj"));
        CHECK_FALSE(std::filesystem::exists(root / "scripts" / "Game.csproj"));
        CHECK(std::filesystem::exists(root / "scripts" / "Swing.cs"));
    }

    TEST_CASE("project.move_scripts - undo leaves a file that changed since and names it") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path root = editor.project_directory();
        write_old_project(root);
        (void) editor.ok("project.move_scripts");
        write_file(root / "assets" / "scripts" / "Swing.cs", "// edited");
        (void) editor.ok("history.undo");
        CHECK(editor_test::read_text_file(root / "assets" / "scripts" / "Swing.cs") == "// edited");
        CHECK_FALSE(std::filesystem::exists(root / "scripts" / "Swing.cs"));
        CHECK(editor_test::read_text_file(root / "scripts" / "enemies" / "Slime.cs") == SLIME);
        CHECK(editor.log().contains(
          core::log_level::WARN,
          "assets/scripts/Swing.cs was changed after the move, so it isn't moved back."
        ));
    }

    TEST_CASE("project.move_scripts - another file at a target refuses the whole move, the same content does not") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path root = editor.project_directory();
        write_old_project(root);
        SUBCASE("other content") {
            write_file(root / "assets" / "scripts" / "Swing.cs", "// another");
            const std::map<std::string, std::string> before = exact_files(root);
            const protocol_response response = editor.send("project.move_scripts");
            REQUIRE_FALSE(response.ok);
            CHECK(response.errorCode == protocol_error_code::INVALID_ARGS);
            CHECK(response.errorMessage ==
                  "Nothing was moved: assets/scripts/Swing.cs already exists with other content. Rename or delete one "
                  "of the two and try again.");
            CHECK(exact_files(root) == before);
        }
        SUBCASE("a Game.csproj of the person's own") {
            write_file(root / "Game.csproj", "<Project><!-- mine --></Project>");
            const std::map<std::string, std::string> before = exact_files(root);
            const protocol_response response = editor.send("project.move_scripts");
            REQUIRE_FALSE(response.ok);
            CHECK(response.errorMessage.starts_with("Nothing was moved: Game.csproj already exists"));
            CHECK(exact_files(root) == before);
        }
        SUBCASE("the Game.csproj a new script made, which nobody touched, gives way") {
            (void) editor.ok("script.create", core::json::object({{"name", "Fresh"}}));
            const std::map<std::string, std::string> before = exact_files(root);
            REQUIRE(before.at("Game.csproj") == engine::game_project_text("assets"));
            (void) editor.ok("project.move_scripts");
            CHECK(editor_test::read_text_file(root / "Game.csproj").find("PropertyGroup") != std::string::npos);
            CHECK_FALSE(std::filesystem::exists(root / "scripts" / "Game.csproj"));
            (void) editor.ok("history.undo");
            CHECK(exact_files(root) == before);
        }
        SUBCASE("the same content counts as moved") {
            (void) editor.ok("script.write", editor_test::script_write_args("assets://scripts/Swing.cs", SWING));
            const std::optional<std::string> uuid = uuid_of(editor, "assets://scripts/Swing.cs");
            const std::map<std::string, std::string> before = exact_files(root);
            (void) editor.ok("project.move_scripts");
            CHECK_FALSE(std::filesystem::exists(root / "scripts" / "Swing.cs"));
            CHECK(uuid_of(editor, "assets://scripts/Swing.cs") == uuid);
            (void) editor.ok("history.undo");
            CHECK(exact_files(root) == before);
        }
    }

    TEST_CASE("plan_script_move - refuses what no script can have, and names both of two different project files") {
        const testing::temp_directory directory("script_move");
        const std::filesystem::path root = directory.path();
        std::filesystem::create_directories(root / "assets");
        write_old_project(root);
        SUBCASE("a folder with # in its name") {
            write_file(root / "scripts" / "C#" / "Player.cs", "// player");
            CHECK(refusal_of(root) ==
                  "Nothing was moved: assets can't have the name of scripts/C#/Player.cs. Rename it and try again.");
        }
        SUBCASE("a file the asset database leaves out") {
            write_file(root / "scripts" / "Player.tmp-1.cs", "// player");
            CHECK(refusal_of(root) ==
                  "Nothing was moved: assets can't have the name of scripts/Player.tmp-1.cs. Rename it and try again.");
        }
        SUBCASE("two project files") {
            write_file(root / "assets" / "scripts" / "Game.csproj", "<Project><!-- mine --></Project>");
            CHECK(refusal_of(root) ==
                  "Nothing was moved: scripts/Game.csproj and assets/scripts/Game.csproj are different. Keep one, "
                  "delete or rename the other, and try again.");
        }
        SUBCASE("a target folder that is a link out of the assets") {
            const testing::temp_directory shared("shared_scripts");
            const std::string failure = testing::link_folder(shared.path(), root / "assets" / "scripts");
            REQUIRE_MESSAGE(failure.empty(), "cannot link a folder: " << failure);
            const std::string refusal = refusal_of(root);
            CAPTURE(refusal);
            CHECK(refusal.starts_with("Nothing was moved: a link leads from "));
            CHECK(refusal.ends_with(" to another folder. Remove the link and try again."));
            std::filesystem::remove(root / "assets" / "scripts");
        }
    }

    TEST_CASE("plan_script_move - names the build files that move, and the paths in them that now lead elsewhere") {
        const testing::temp_directory directory("script_move");
        const std::filesystem::path root = directory.path();
        std::filesystem::create_directories(root / "assets");
        write_file(root / "scripts" / "Swing.cs", SWING);
        write_file(root / "scripts" / "Game.csproj", engine::game_project_text("assets"));
        SUBCASE("without a path of its own") {
            write_file(
              root / "scripts" / "NuGet.config",
              "<configuration><add value=\"https://x/y\" /></configuration>"
            );
            CHECK(notes_of(root) == "- NuGet.config moved to the project folder.\n");
        }
        SUBCASE("with some") {
            write_file(
              root / "scripts" / "NuGet.config",
              "<configuration><add key=\"a\" value=\"../packages\" />"
              "<add key='b' value='..\\more' /></configuration>"
            );
            write_file(
              root / "scripts" / "Directory.Build.props",
              "<Project><Import Project=\"$(MSBuildThisFileDirectory)x.props\" /><A>\n ./out </A></Project>"
            );
            const std::string notes = notes_of(root);
            CAPTURE(notes);
            CHECK(notes.find(
              "! NuGet.config names paths relative to its old folder: ../packages, ..\\more. Check them.\n"
            ) != std::string::npos);
            CHECK(notes.find(
              "! Directory.Build.props names paths relative to its old folder: $(MSBuildThisFileDirectory)x.props, "
              "./out. Check them.\n"
            ) != std::string::npos);
        }
    }

    TEST_CASE("plan_script_move - a linked Game.csproj stays and is named, as is any other linked file") {
        const testing::temp_directory directory("script_move");
        const std::filesystem::path root = directory.path();
        std::filesystem::create_directories(root / "assets");
        write_file(root / "scripts" / "Swing.cs", SWING);
        write_file(root / "shared.txt", "<Project />");
        std::error_code error = {};
        std::filesystem::create_symlink(root / "shared.txt", root / "scripts" / "Game.csproj", error);
        if (error) {
            MESSAGE("Cannot create a file symlink on this account: " << error.message());
            return;
        }
        std::filesystem::create_symlink(root / "shared.txt", root / "scripts" / "notes.txt", error);
        REQUIRE_FALSE(error);
        CHECK(notes_of(root) ==
              "! scripts/Game.csproj is a link, so it stays. Put the file itself into the project folder.\n"
              "! notes.txt stays in the scripts folder: only scripts and their build files are moved.\n");
    }

#if CONJURE_PLATFORM_WINDOWS
    TEST_CASE("project.move_scripts - a script gets the name its folder has on disk, in whatever case that is") {
        editor_test::headless_editor_options options = {};
        std::string arrived = {};
        SUBCASE("the scripts folder itself") {
            options.beforeStart = [](const std::filesystem::path &root) {
                write_file(root / "assets" / "Scripts" / "Door.cs", "public class Door {}\n");
            };
            arrived = "assets://Scripts/enemies/Slime.cs";
        }
        SUBCASE("a folder in it") {
            options.beforeStart = [](const std::filesystem::path &root) {
                write_file(root / "assets" / "scripts" / "Enemies" / "Door.cs", "public class Door {}\n");
            };
            arrived = "assets://scripts/Enemies/Slime.cs";
        }
        SUBCASE("the scripts folder with the Game.csproj in it") {
            options.beforeStart = [](const std::filesystem::path &root) {
                write_file(root / "assets" / "Scripts" / "Door.cs", "public class Door {}\n");
                write_file(root / "assets" / "Scripts" / "Game.csproj", old_project_text());
            };
            arrived = "assets://Scripts/enemies/Slime.cs";
        }
        editor_test::headless_editor editor(options);
        const std::filesystem::path root = editor.project_directory();
        write_old_project(root);
        const std::map<std::string, std::string> before = exact_files(root);
        (void) editor.ok("project.move_scripts");
        CHECK(uuid_of(editor, arrived).has_value());
        CHECK_FALSE(uuid_of(editor, "assets://Scripts/Game.csproj").has_value());
        CHECK(exact_files(root).count("assets/Scripts/Game.csproj.meta") == 0);
        CHECK(editor.ok("script.list").root()["scripts"].size() == 3);
    #if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
        // A second spelling of a script is a copy to the asset database, and a compile says so.
        editor.context().set_dotnet_executable(editor_test::missing_dotnet_executable());
        CHECK(editor.fail("script.compile") == protocol_error_code::NOT_AVAILABLE);
        CHECK_FALSE(editor.log().contains(core::log_level::WARN, "Slime.cs"));
    #endif
        (void) editor.ok("history.undo");
        CHECK(exact_files(root) == before);
    }
#endif

    TEST_CASE("project.move_scripts - own Compile lines refuse the move and change nothing") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path root = editor.project_directory();
        write_old_project(root);
        write_file(
          root / "scripts" / "Game.csproj",
          "<Project Sdk=\"Microsoft.NET.Sdk\"><ItemGroup><Compile Include=\"Swing.cs\" /></ItemGroup></Project>"
        );
        const std::map<std::string, std::string> before = exact_files(root);
        const protocol_response response = editor.send("project.move_scripts");
        REQUIRE_FALSE(response.ok);
        CHECK(response.errorCode == protocol_error_code::INVALID_ARGS);
        CHECK(response.errorMessage.starts_with("scripts/Game.csproj has its own Compile lines"));
        CHECK(exact_files(root) == before);
        CHECK(editor.context().undo().size() == 0);
    }

    TEST_CASE("project.move_scripts - build files, the generated UI code and the assembly setting go along") {
        editor_test::headless_editor_options options = {};
        options.extraProjectJson = R"("scripting": {"assembly": "scripts/bin/Debug/Game.dll", "kept": 1})";
        editor_test::headless_editor editor(options);
        const std::filesystem::path root = editor.project_directory();
        write_old_project(root);
        write_file(root / "scripts" / "NuGet.config", "<configuration />");
        write_file(root / "scripts" / "global.json", "{}");
        write_file(root / "scripts" / "notes.txt", "mine");
        write_file(root / "scripts" / "Generated" / "UI" / "Hud.g.cs", "// Hud");
        write_file(root / "scripts" / "Generated" / "UI" / "ui_contracts.json", "{\"contracts\": []}");
        write_file(root / "global.json", "{\"sdk\": {}}");
        const std::map<std::string, std::string> before = exact_files(root);

        const core::json::document moved = editor.ok("project.move_scripts");
        const std::map<std::string, std::string> after = exact_files(root);
        CHECK(after.at("NuGet.config") == "<configuration />");
        CHECK(after.at("global.json") == "{\"sdk\": {}}");
        CHECK(after.at("scripts/global.json") == "{}");
        CHECK(after.at("scripts/notes.txt") == "mine");
        CHECK(after.contains("assets/scripts/Generated/UI/Hud.g.cs"));
        CHECK(after.at("assets/scripts/Generated/UI/ui.contracts.json") == "{\"contracts\": []}");
        CHECK_FALSE(after.contains("assets/scripts/Generated/UI/ui_contracts.json"));
        const std::string notes = text_of(moved.root()["notes"]);
        CHECK(notes.find("scripts/global.json stays, because the project folder has one.") != std::string::npos);
        CHECK(notes.find("notes.txt stays in the scripts folder") != std::string::npos);
        REQUIRE(editor.context().project() != nullptr);
        CHECK(editor.context().project()->description().scripting.gameAssembly.generic_string() ==
              ".conjure/scripts/bin/Debug/Game.dll");
        CHECK(after.at("project.json").find("\"kept\": 1") != std::string::npos);

        (void) editor.ok("history.undo");
        CHECK(exact_files(root) == before);
        CHECK(editor.context().project()->description().scripting.gameAssembly.generic_string() ==
              "scripts/bin/Debug/Game.dll");
    }

    TEST_CASE("project.move_scripts - a Game.csproj dragged into the assets goes to the project folder, and back") {
        editor_test::headless_editor_options options = {};
        options.beforeStart = [](const std::filesystem::path &root) {
            write_file(root / "assets" / "scripts" / "Swing.cs", SWING);
            write_file(root / "assets" / "scripts" / "Game.csproj", old_project_text());
        };
        editor_test::headless_editor editor(options);
        const std::filesystem::path root = editor.project_directory();
        const std::map<std::string, std::string> before = exact_files(root);
        const core::json::document moved = editor.ok("project.move_scripts");
        CHECK(moved.root()["scripts"].as_u64() == 0);
        CHECK(std::filesystem::is_regular_file(root / "Game.csproj"));
        CHECK_FALSE(std::filesystem::exists(root / "assets" / "scripts" / "Game.csproj"));
        CHECK_FALSE(std::filesystem::exists(root / "assets" / "scripts" / "Game.csproj.meta"));
        CHECK(std::filesystem::is_regular_file(root / "assets" / "scripts" / "Swing.cs"));
        (void) editor.ok("history.undo");
        CHECK(exact_files(root) == before);
    }

    TEST_CASE("project.move_scripts - a linked folder stays and is named") {
        editor_test::headless_editor editor = {};
        const testing::temp_directory shared("shared_scripts");
        write_file(shared.path() / "Shared.cs", "// shared");
        const std::filesystem::path root = editor.project_directory();
        write_old_project(root);
        const std::string failure = testing::link_folder(shared.path(), root / "scripts" / "shared");
        REQUIRE_MESSAGE(failure.empty(), "cannot link a folder: " << failure);
        const core::json::document moved = editor.ok("project.move_scripts");
        CHECK(text_of(moved.root()["notes"]).find("scripts/shared is a link, so it stays.") != std::string::npos);
        CHECK(std::filesystem::exists(root / "scripts" / "shared" / "Shared.cs"));
        CHECK_FALSE(std::filesystem::exists(root / "assets" / "scripts" / "shared"));
        CHECK(editor_test::read_text_file(shared.path() / "Shared.cs") == "// shared");
        std::filesystem::remove(root / "scripts" / "shared");
    }

    TEST_CASE("carry_out_script_move - a file that cannot be moved takes back what was moved before it") {
        const testing::temp_directory directory("script_move");
        const std::filesystem::path root = directory.path();
        write_old_project(root);
        const core::result<script_move_plan> plan = plan_script_move(folders_of(root));
        CONJURE_REQUIRE_OK(plan);
        REQUIRE(plan.value().files.size() == 3);
        // After the plan somebody puts a file where the subfolder has to go.
        write_file(root / "assets" / "scripts" / "enemies", "in the way");
        const std::map<std::string, std::string> before = exact_files(root);
        bool unchanged = false;
        const core::result<script_move_record> moved =
          carry_out_script_move(folders_of(root), plan.value(), unchanged);
        REQUIRE_FALSE(moved.has_value());
        CHECK(moved.get_error().message().starts_with("cannot move 'scripts/enemies/Slime.cs'"));
        CHECK(unchanged);
        CHECK(exact_files(root) == before);
    }

    TEST_CASE("project.move_scripts - a move that was cut off is offered again and finishes") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path root = editor.project_directory();
        write_old_project(root);
        script_move_plan plan = plan_script_move(folders_of(root)).value();
        REQUIRE(plan.files.size() == 3);
        SUBCASE("after the first script") {
            plan.files.resize(1);
        }
        SUBCASE("before Game.csproj, the last file") {
            plan.files.resize(2);
        }
        bool unchanged = false;
        CONJURE_REQUIRE_OK(carry_out_script_move(folders_of(root), plan, unchanged));
        REQUIRE(offer_of(root).has_value());
        (void) editor.ok("project.move_scripts");
        CHECK_FALSE(offer_of(root).has_value());
        const std::map<std::string, std::string> after = exact_files(root);
        CHECK(after.at("assets/scripts/Swing.cs") == SWING);
        CHECK(after.at("assets/scripts/enemies/Slime.cs") == SLIME);
        CHECK(after.contains("Game.csproj"));
    }

#if !CONJURE_PLATFORM_WINDOWS
    TEST_CASE("project.move_scripts - a script whose name no asset can have refuses the move and is named") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path root = editor.project_directory();
        write_old_project(root);
        write_file(root / "scripts" / "Boss?.cs", "// boss");
        const std::map<std::string, std::string> before = exact_files(root);
        const protocol_response response = editor.send("project.move_scripts");
        REQUIRE_FALSE(response.ok);
        CHECK(response.errorMessage ==
              "Nothing was moved: assets can't have the name of scripts/Boss?.cs. Rename it and try again.");
        CHECK(exact_files(root) == before);
    }
#endif

    TEST_CASE("project.move_scripts - without anything to move, and a record that leads out of the project") {
        editor_test::headless_editor editor = {};
        const protocol_response nothing = editor.send("project.move_scripts");
        REQUIRE_FALSE(nothing.ok);
        CHECK(nothing.errorCode == protocol_error_code::PATH_NOT_FOUND);
        for (const std::string_view path : {"../Swing.cs", "assets/../../Swing.cs", ""}) {
            CAPTURE(path);
            const protocol_response outside = editor.send("project.move_scripts", core::json::object({
              {"back", core::json::object({
                {"files", core::json::document::parse(std::format(
                  R"([{{"from": "{}", "to": "assets/scripts/Swing.cs", "hash": "0"}}])", path
                )).value()},
              })},
            }));
            REQUIRE_FALSE(outside.ok);
            CHECK(outside.errorCode == protocol_error_code::INVALID_ARGS);
        }
    }

    /*-----------------------------------------------------------------------*/
    // Who is asked

    TEST_CASE("editor - a run without a person moves no script and warns once") {
        editor_test::headless_editor_options options = {};
        std::map<std::string, std::string> before = {};
        options.beforeStart = [&before](const std::filesystem::path &root) {
            write_old_project(root);
            before = exact_files(root / "scripts");
        };
        editor_test::headless_editor editor(options);
        editor.pump(3);
        CHECK(exact_files(editor.project_directory() / "scripts") == before);
        CHECK(editor.context().script_move_prompt() == nullptr);
        CHECK(editor.log().count(core::log_level::WARN) == 1);
        CHECK(editor.log().contains(
          core::log_level::WARN,
          "This project has 2 scripts in 'scripts'. Conjure only uses scripts in the assets folder. Open the project "
          "in the editor to move them, or send project.move_scripts."
        ));
    }

    TEST_CASE("editor_context::look_for_old_scripts - asks a person about an old project alone") {
        editor_test::headless_editor editor = {};
        editor_context &context = editor.context();
        const std::filesystem::path root = editor.project_directory();
        context.set_script_move_prompt_enabled(true);
        (void) editor.ok("script.create", core::json::object({{"name", "Fresh"}}));
        context.look_for_old_scripts();
        CHECK(context.script_move_prompt() == nullptr);

        write_file(root / "scripts" / "Swing.cs", SWING);
        context.look_for_old_scripts();
        REQUIRE(context.script_move_prompt() != nullptr);
        CHECK(context.script_move_prompt()->files == std::vector<std::string>{"scripts/Swing.cs"});
        CHECK(editor.log().count(core::log_level::WARN) == 0);

        // Not now, and the next opening asks again.
        context.dismiss_script_move_prompt();
        CHECK(context.script_move_prompt() == nullptr);
        CHECK(std::filesystem::exists(root / "scripts" / "Swing.cs"));
        context.look_for_old_scripts();
        REQUIRE(context.script_move_prompt() != nullptr);

        // Moved by an agent, there is nothing left to ask.
        (void) editor.ok("project.move_scripts");
        CHECK(context.script_move_prompt() == nullptr);
    }

    TEST_CASE("editor_context::look_for_old_scripts - a scripts folder that is a link is named, not asked about") {
        editor_test::headless_editor editor = {};
        editor_context &context = editor.context();
        const std::filesystem::path root = editor.project_directory();
        const testing::temp_directory shared("shared_scripts");
        context.set_script_move_prompt_enabled(true);
        std::filesystem::path target = shared.path();
        bool isNamed = false;
        SUBCASE("to scripts elsewhere") {
            write_file(shared.path() / "Shared.cs", "// shared");
            isNamed = true;
        }
        SUBCASE("to other files") {
            write_file(shared.path() / "deploy.py", "# a tool");
        }
        SUBCASE("to the scripts in the assets") {
            write_file(root / "assets" / "scripts" / "Swing.cs", SWING);
            target = root / "assets" / "scripts";
        }
        const std::string failure = testing::link_folder(target, root / "scripts");
        REQUIRE_MESSAGE(failure.empty(), "cannot link a folder: " << failure);
        context.look_for_old_scripts();
        CHECK(context.script_move_prompt() == nullptr);
        CHECK(editor.log().count(core::log_level::WARN) == (isNamed ? 1u : 0u));
        CHECK(editor.log().contains(
          core::log_level::WARN,
          "The folder scripts is a link, so it stays. Put the scripts themselves into the assets folder."
        ) == isNamed);
        std::filesystem::remove(root / "scripts");
    }

#if !CONJURE_PLATFORM_WINDOWS
    TEST_CASE("editor_context::look_for_old_scripts - a folder that can't be listed is named, and nothing is asked") {
        editor_test::headless_editor editor = {};
        const std::filesystem::path root = editor.project_directory();
        write_old_project(root);
        const std::filesystem::path locked = root / "scripts" / "enemies";
        std::filesystem::permissions(locked, std::filesystem::perms::none);
        std::error_code probe = {};
        const std::filesystem::directory_iterator listing(locked, probe);
        if (probe) {
            editor.context().set_script_move_prompt_enabled(true);
            editor.context().look_for_old_scripts();
        } else {
            MESSAGE("the folder stays readable for this user: nothing to check");
        }
        std::filesystem::permissions(locked, std::filesystem::perms::owner_all);
        if (probe) {
            CHECK(editor.context().script_move_prompt() == nullptr);
            CHECK(editor.log().contains(core::log_level::WARN, "cannot list "));
        }
    }
#endif

    /*-----------------------------------------------------------------------*/
    // The moved project builds

#if defined(CONJURE_WITH_SCRIPTING) && CONJURE_WITH_SCRIPTING
    TEST_CASE("project.move_scripts - a scripts folder dragged into the assets with its builds compiles after the move "
              "[dotnet][slow]" * doctest::timeout(600)) {
        CONJURE_TEST_REQUIRE(testing::precondition::DOTNET_RUNTIME);
        REQUIRE_MESSAGE(editor_test::dotnet_available(), "no dotnet answers --version: the [dotnet] case cannot run");
        editor_test::headless_editor_options options = {};
        options.beforeStart = [](const std::filesystem::path &root) {
            const std::filesystem::path scripts = root / "assets" / "scripts";
            write_file(scripts / "Swing.cs", SWING);
            write_file(scripts / "Game.csproj", old_project_text());
            write_file(scripts / "bin" / "Debug" / "Game.dll", "built");
            // Compiled as well, it would name every attribute of the assembly a second time.
            write_file(scripts / "obj" / "Debug" / "Game.AssemblyInfo.cs", "this is no C#");
        };
        editor_test::headless_editor editor(options);
        editor.context().set_dotnet_executable("dotnet");
        (void) editor.ok("project.move_scripts");
        const protocol_response response = editor.send("script.compile");
        REQUIRE_MESSAGE(response.ok, response.errorMessage << " " << response.errorDetails.to_string());
        CHECK(response.result.root()["succeeded"].as_bool(false));
        CHECK(std::filesystem::is_regular_file(
          engine::built_game_assembly(editor.project_directory(), "Debug")
        ));
    }
#endif
}
