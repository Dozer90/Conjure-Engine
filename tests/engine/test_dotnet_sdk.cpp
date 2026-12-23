#include "conjure/testing/doctest.h"

#include "conjure/testing/temp_directory.h"
#include "conjure/testing/test_assets.h"

#include "conjure/core/error.h"
#include "conjure/core/platform_detect.h"
#include "conjure/core/string_utils.h"
#include "conjure/core/types.h"
#include "conjure/engine/export.h"

#include <array>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

// The .NET SDK functions of export.h (owner decision OWN-INSTALL), a topic file beside test_export.cpp: the SDK
// version global.json names, baked in at configure time, the download page, the version comparison and the probe.
// The probe runs against stand-ins: a program that does not
// exist, conjure_process_child (which answers --version with its usage line and exit code 2, as a dotnet without an
// SDK answers with an error), and a copy of it that replays a fixed mode (process_child.cpp, "<program>.replay"),
// standing in for a dotnet that prints a version or never answers. Beside them, the Conjure.Ui reference a game's
// scripts project made before Conjure.Ui existed gains (tests/assets/legacy/pre_ui_scripts holds such a project file).

using namespace conjure;
using namespace conjure::engine;

namespace {

    /// <summary>
    /// The three numbers of required_dotnet_sdk_version().
    /// </summary>
    [[nodiscard]] std::array<u32, 3> required_numbers() {
        std::array<u32, 3> numbers = {};
        const std::vector<std::string_view> parts = core::str::split(required_dotnet_sdk_version(), '.');
        REQUIRE(parts.size() == numbers.size());
        for (usize index = 0; index < numbers.size(); ++index) {
            CAPTURE(index);
            const std::optional<u32> number = core::str::parse_integer<u32>(parts[index]);
            REQUIRE(number.has_value());
            numbers[index] = *number;
        }
        return numbers;
    }

    [[nodiscard]] std::string version_text(const std::array<u32, 3> &numbers) {
        return std::format("{}.{}.{}", numbers[0], numbers[1], numbers[2]);
    }

    /// <summary>
    /// A copy of conjure_process_child in 'directory' that runs 'replay' (a mode and its words) whatever arguments
    /// it gets, standing in for a dotnet; returns its path.
    /// </summary>
    [[nodiscard]] std::filesystem::path fake_dotnet(const testing::temp_directory &directory, std::string_view replay) {
        const core::result<std::filesystem::path> fake = testing::replaying_copy(
          directory,
          std::filesystem::path(CONJURE_ENGINE_TEST_PROCESS_CHILD),
          "fake_dotnet",
          replay
        );
        CONJURE_REQUIRE_OK(fake);
        return fake.value();
    }

    [[nodiscard]] std::string read_bytes(const std::filesystem::path &path) {
        std::ifstream stream(path, std::ios::binary);
        REQUIRE_MESSAGE(stream.is_open(), "cannot open " << path.generic_string());
        return std::string(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
    }

    /// <summary>
    /// The ItemGroup of a scripts project's references: from the line that opens the group holding the Conjure.Managed
    /// reference to the end of that group.
    /// </summary>
    [[nodiscard]] std::string reference_group(std::string_view project) {
        const usize managed = project.find("<Reference Include=\"Conjure.Managed\"");
        REQUIRE(managed != std::string_view::npos);
        const usize start = project.rfind("<ItemGroup>", managed);
        const usize end = project.find("</ItemGroup>", managed);
        REQUIRE(start != std::string_view::npos);
        REQUIRE(end != std::string_view::npos);
        return std::string(project.substr(start, end - start));
    }

    // The game template managed/Conjure.Templates/Game/Game.csproj and the one script.create wrote before Conjure.Ui
    // existed.
    [[nodiscard]] std::string game_template() {
        const std::filesystem::path templates =
          std::filesystem::path(CONJURE_ENGINE_TEST_SOURCE_DIR) / "managed" / "Conjure.Templates";
        return read_bytes(templates / "Game" / "Game.csproj");
    }

    [[nodiscard]] std::string pre_ui_game_project() {
        return read_bytes(testing::repo_asset("legacy/pre_ui_scripts/Game.csproj"));
    }
}

TEST_SUITE("engine/dotnet_sdk") {

    TEST_CASE("dotnet_sdk - the required version is the one global.json names") {
        CHECK(required_dotnet_sdk_version() == CONJURE_ENGINE_TEST_GLOBAL_JSON_SDK);
        CHECK(is_usable_dotnet_sdk_version(required_dotnet_sdk_version()));
    }

    TEST_CASE("dotnet_sdk - the download page is Microsoft's page of the required release") {
        const std::array<u32, 3> required = required_numbers();
        const std::string page = dotnet_sdk_download_page();
        CHECK(page == std::format("https://dotnet.microsoft.com/download/dotnet/{}.{}", required[0], required[1]));
    }

    TEST_CASE("dotnet_sdk - the required version and later ones are usable, earlier ones and prereleases are not") {
        const std::array<u32, 3> required = required_numbers();
        std::array<u32, 3> later = required;
        bool usable = false;
        std::string version = {};
        SUBCASE("the required version itself") {
            version = version_text(required);
            usable = true;
        }
        SUBCASE("a later patch, feature band, minor and major") {
            for (usize index = 0; index < later.size(); ++index) {
                CAPTURE(index);
                later = required;
                ++later[index];
                CHECK(is_usable_dotnet_sdk_version(version_text(later)));
            }
            version = version_text(required);
            usable = true;
        }
        SUBCASE("an earlier version in each position that is not zero") {
            for (usize index = 0; index < required.size(); ++index) {
                CAPTURE(index);
                if (required[index] == 0) {
                    continue;
                }
                std::array<u32, 3> earlier = required;
                --earlier[index];
                CHECK_FALSE(is_usable_dotnet_sdk_version(version_text(earlier)));
            }
            version = "0.0.0";
            usable = false;
        }
        SUBCASE("a prerelease of the required version") {
            version = version_text(required) + "-rc.2.25502.107";
            usable = false;
        }
        SUBCASE("a prerelease of a later major") {
            later[0] = required[0] + 1;
            version = version_text(later) + "-preview.1";
            usable = true;
        }
        SUBCASE("build metadata after the required version") {
            version = version_text(required) + "+abc123";
            usable = true;
        }
        SUBCASE("whitespace and a line end around the version") {
            version = " " + version_text(required) + "\r\n";
            usable = true;
        }
        CAPTURE(version);
        CHECK(is_usable_dotnet_sdk_version(version) == usable);
    }

    TEST_CASE("dotnet_sdk - text that is no version is not usable") {
        const std::string required = std::string(required_dotnet_sdk_version());
        const std::array<std::string, 9> texts = {
            "",
            "10",
            "10.0",
            "SDK",
            required + "x",
            required + ".1",
            "-" + required,
            "+" + required,
            "99999999999.0.0",
        };
        for (const std::string &text : texts) {
            CAPTURE(text);
            CHECK_FALSE(is_usable_dotnet_sdk_version(text));
        }
    }

    TEST_CASE("dotnet_sdk - the message names what was found, the required version and the download page") {
        const std::string message = missing_dotnet_sdk_message("'dotnet' could not be started");
        CHECK(message.find("'dotnet' could not be started") != std::string::npos);
        CHECK(message.find(std::string(required_dotnet_sdk_version())) != std::string::npos);
        CHECK(message.find("global.json") != std::string::npos);
        CHECK(message.find(dotnet_sdk_download_page()) != std::string::npos);
    }

    TEST_CASE("dotnet_sdk - find_dotnet_sdk fails naming a dotnet that cannot be started") {
        testing::temp_directory directory("engine_dotnet_sdk_missing");
        const std::filesystem::path missing = directory.file("no_dotnet_here");
        const std::u8string missingText = missing.u8string();
        const std::string dotnet(missingText.begin(), missingText.end());
        const core::result<std::string> found = find_dotnet_sdk(dotnet, directory.path(), 30.0);
        CONJURE_CHECK_ERROR(found, core::error_code::DEPENDENCY_FAILURE);
        REQUIRE_FALSE(found.has_value());
        const std::string_view message = found.get_error().message();
        CHECK(message.find("no_dotnet_here") != std::string_view::npos);
        CHECK(message.find("could not be started") != std::string_view::npos);
        CHECK(message.find(required_dotnet_sdk_version()) != std::string_view::npos);
        CHECK(message.find(dotnet_sdk_download_page()) != std::string_view::npos);
    }

    TEST_CASE("regression - code sweep F193 dotnet_sdk - find_dotnet_sdk in a folder Windows starts no tool in names "
      "the folder and no SDK") {
        const testing::temp_directory directory("engine_dotnet_sdk_deep");
        const std::filesystem::path deep = directory.deep();
        const std::u8string missing = directory.file("no_dotnet_here").u8string();
        const core::result<std::string> found =
          find_dotnet_sdk(std::string(missing.begin(), missing.end()), deep, 30.0);
        REQUIRE_FALSE(found.has_value());
        const std::string message = found.get_error().message();
        CAPTURE(message);
        if constexpr (CONJURE_PLATFORM_WINDOWS == 1) {
            CONJURE_CHECK_ERROR(found, core::error_code::UNSUPPORTED);
            CHECK(message == deep_build_folder_message(deep));
        } else {
            CONJURE_CHECK_ERROR(found, core::error_code::DEPENDENCY_FAILURE);
        }
    }

    TEST_CASE("dotnet_sdk - find_dotnet_sdk fails on a dotnet that answers --version with an error and quotes it") {
        // conjure_process_child prints "unknown mode '--version'" and exits with 2, as a dotnet host without an SDK
        // prints "No .NET SDKs were found" and exits with an error.
        testing::temp_directory directory("engine_dotnet_sdk_no_sdk");
        const core::result<std::string> found =
          find_dotnet_sdk(CONJURE_ENGINE_TEST_PROCESS_CHILD, directory.path(), 30.0);
        CONJURE_CHECK_ERROR(found, core::error_code::DEPENDENCY_FAILURE);
        REQUIRE_FALSE(found.has_value());
        const std::string_view message = found.get_error().message();
        CHECK(message.find("--version' exited with 2") != std::string_view::npos);
        CHECK(message.find("unknown mode '--version'") != std::string_view::npos);
        CHECK(message.find(dotnet_sdk_download_page()) != std::string_view::npos);
    }

    TEST_CASE("dotnet_sdk - find_dotnet_sdk returns the version a dotnet reports and refuses an older one") {
        testing::temp_directory directory("engine_dotnet_sdk_version");
        const std::array<u32, 3> required = required_numbers();
        std::string reported = version_text(required);
        bool usable = true;
        SUBCASE("the required version") {
            usable = true;
        }
        SUBCASE("a later major") {
            std::array<u32, 3> later = required;
            ++later[0];
            reported = version_text(later);
            usable = true;
        }
        SUBCASE("an older version") {
            reported = "1.0.100";
            usable = false;
        }
        SUBCASE("a prerelease of the required version") {
            reported = version_text(required) + "-rc.1";
            usable = false;
        }
        CAPTURE(reported);
        const std::filesystem::path fake = fake_dotnet(directory, "echo " + reported);
        const std::u8string fakeText = fake.u8string();
        const core::result<std::string> found =
          find_dotnet_sdk(std::string(fakeText.begin(), fakeText.end()), directory.path(), 30.0);
        if (usable) {
            CONJURE_REQUIRE_OK(found);
            CHECK(found.value() == reported);
            return;
        }
        CONJURE_CHECK_ERROR(found, core::error_code::DEPENDENCY_FAILURE);
        REQUIRE_FALSE(found.has_value());
        const std::string_view message = found.get_error().message();
        CHECK(message.find(std::format("reports the SDK '{}'", reported)) != std::string_view::npos);
        CHECK(message.find(required_dotnet_sdk_version()) != std::string_view::npos);
    }

    TEST_CASE("dotnet_sdk - find_dotnet_sdk runs dotnet in the working directory it is given") {
        // dotnet reads the global.json in or above its current directory, so the export (in the project root) and
        // script.compile (in the scripts root) depend on the directory reaching the child. The stand-in prints its
        // current directory as the version, which the message quotes.
        testing::temp_directory directory("engine_dotnet_sdk_directory");
        const std::filesystem::path fake = fake_dotnet(directory, "cwd");
        const std::filesystem::path workingDirectory = directory.path() / "project" / "scripts";
        std::error_code error = {};
        std::filesystem::create_directories(workingDirectory, error);
        REQUIRE_FALSE(error);
        const std::u8string fakeText = fake.u8string();
        const core::result<std::string> found =
          find_dotnet_sdk(std::string(fakeText.begin(), fakeText.end()), workingDirectory, 30.0);
        CONJURE_CHECK_ERROR(found, core::error_code::DEPENDENCY_FAILURE);
        REQUIRE_FALSE(found.has_value());
        const std::string message(found.get_error().message());
        CAPTURE(message);
        const std::string_view opening = "reports the SDK '";
        const usize start = message.find(opening);
        REQUIRE(start != std::string::npos);
        const usize first = start + opening.size();
        const usize end = message.find('\'', first);
        REQUIRE(end != std::string::npos);
        const std::filesystem::path reported(message.substr(first, end - first));
        CHECK(std::filesystem::equivalent(reported, workingDirectory, error));
        CHECK_FALSE(error);
    }

    TEST_CASE("dotnet_sdk - find_dotnet_sdk gives up on a dotnet that does not answer in time") {
        testing::temp_directory directory("engine_dotnet_sdk_timeout");
        const std::filesystem::path fake = fake_dotnet(directory, "sleep 20000");
        const std::u8string fakeText = fake.u8string();
        const core::result<std::string> found =
          find_dotnet_sdk(std::string(fakeText.begin(), fakeText.end()), directory.path(), 0.5);
        CONJURE_CHECK_ERROR(found, core::error_code::DEPENDENCY_FAILURE);
        REQUIRE_FALSE(found.has_value());
        CHECK(found.get_error().message().find("did not answer within 0.5 s") != std::string_view::npos);
    }

    TEST_CASE("game_project_with_ui_reference - a project made before Conjure.Ui gains the template's reference") {
        // Conjure.Managed's API names Color and the engine's exception base class, which moved to Conjure.Ui: such a
        // project compiles a script that names them only with this reference (CS1070, CS0012).
        const std::string old = pre_ui_game_project();
        const std::string current = game_template();
        REQUIRE(old.find("Conjure.Ui") == std::string::npos);
        REQUIRE(current.find("Include=\"Conjure.Ui\"") != std::string::npos);

        const core::result<std::optional<std::string>> updated = game_project_with_ui_reference(old);
        CONJURE_REQUIRE_OK(updated);
        REQUIRE(updated.value().has_value());
        const std::string &text = *updated.value();
        // The references read as the template's do, and nothing outside the inserted lines changed.
        CHECK(reference_group(text) == reference_group(current));
        const std::string_view inserted =
          "\n    <Reference Include=\"Conjure.Ui\">\n      <HintPath>$(ConjureManagedDir)/Conjure.Ui.dll</HintPath>\n"
          "      <Private>false</Private>\n    </Reference>";
        CHECK(text.size() == old.size() + inserted.size());
        CHECK(core::str::replace_all(text, inserted, "") == old);

        // A project that has the reference is left alone, the template included.
        const core::result<std::optional<std::string>> again = game_project_with_ui_reference(text);
        CONJURE_REQUIRE_OK(again);
        CHECK_FALSE(again.value().has_value());
        const core::result<std::optional<std::string>> templated = game_project_with_ui_reference(current);
        CONJURE_REQUIRE_OK(templated);
        CHECK_FALSE(templated.value().has_value());
    }

    TEST_CASE("game_project_with_ui_reference - CRLF line ends are kept and the indentation follows the reference") {
        const std::string text =
          "<Project>\r\n\t<ItemGroup>\r\n\t\t<Reference Include=\"Conjure.Managed\">\r\n"
          "\t\t\t<HintPath>x</HintPath>\r\n\t\t</Reference>\r\n\t</ItemGroup>\r\n</Project>\r\n";
        const core::result<std::optional<std::string>> updated = game_project_with_ui_reference(text);
        CONJURE_REQUIRE_OK(updated);
        REQUIRE(updated.value().has_value());
        CHECK(
          *updated.value() ==
          "<Project>\r\n\t<ItemGroup>\r\n\t\t<Reference Include=\"Conjure.Managed\">\r\n"
          "\t\t\t<HintPath>x</HintPath>\r\n\t\t</Reference>\r\n"
          "\t\t<Reference Include=\"Conjure.Ui\">\r\n"
          "\t\t  <HintPath>$(ConjureManagedDir)/Conjure.Ui.dll</HintPath>\r\n"
          "\t\t  <Private>false</Private>\r\n\t\t</Reference>\r\n\t</ItemGroup>\r\n</Project>\r\n"
        );
    }

    TEST_CASE("game_project_with_ui_reference - without a Conjure.Managed reference the reference gets an ItemGroup") {
        const core::result<std::optional<std::string>> updated =
          game_project_with_ui_reference("<Project Sdk=\"Microsoft.NET.Sdk\">\n</Project>\n");
        CONJURE_REQUIRE_OK(updated);
        REQUIRE(updated.value().has_value());
        CHECK(
          *updated.value() ==
          "<Project Sdk=\"Microsoft.NET.Sdk\">\n  <ItemGroup>\n    <Reference Include=\"Conjure.Ui\">\n"
          "      <HintPath>$(ConjureManagedDir)/Conjure.Ui.dll</HintPath>\n      <Private>false</Private>\n"
          "    </Reference>\n  </ItemGroup>\n</Project>\n"
        );

        // Text with neither a Conjure.Managed reference nor an end has nowhere to take it.
        const core::result<std::optional<std::string>> refused = game_project_with_ui_reference("<Project />\n");
        CONJURE_CHECK_ERROR(refused, core::error_code::INVALID_ARGUMENT);
    }

    TEST_CASE("game_project_with_ui_reference - a self-closing Conjure.Managed reference keeps the new one beside it") {
        // MSBuild takes metadata as attributes too. The first </Reference> after this one closes a reference in a
        // Debug-only ItemGroup: a Conjure.Ui reference there would leave a Release build (an export) without it.
        const std::string text =
          "<Project>\n  <ItemGroup>\n"
          "    <Reference Include=\"Conjure.Managed\" HintPath=\"$(ConjureManagedDir)/Conjure.Managed.dll\" "
          "Private=\"false\" />\n"
          "  </ItemGroup>\n  <ItemGroup Condition=\"'$(Configuration)' == 'Debug'\">\n"
          "    <Reference Include=\"DebugHelpers\"><HintPath>libs/DebugHelpers.dll</HintPath></Reference>\n"
          "  </ItemGroup>\n</Project>\n";
        const core::result<std::optional<std::string>> updated = game_project_with_ui_reference(text);
        CONJURE_REQUIRE_OK(updated);
        REQUIRE(updated.value().has_value());
        CHECK(
          *updated.value() ==
          "<Project>\n  <ItemGroup>\n"
          "    <Reference Include=\"Conjure.Managed\" HintPath=\"$(ConjureManagedDir)/Conjure.Managed.dll\" "
          "Private=\"false\" />\n"
          "    <Reference Include=\"Conjure.Ui\">\n      <HintPath>$(ConjureManagedDir)/Conjure.Ui.dll</HintPath>\n"
          "      <Private>false</Private>\n    </Reference>\n"
          "  </ItemGroup>\n  <ItemGroup Condition=\"'$(Configuration)' == 'Debug'\">\n"
          "    <Reference Include=\"DebugHelpers\"><HintPath>libs/DebugHelpers.dll</HintPath></Reference>\n"
          "  </ItemGroup>\n</Project>\n"
        );
    }

    TEST_CASE("game_project_with_ui_reference - a reference on its ItemGroup's line indents by its blanks") {
        // Hand-edited projects can put the ItemGroup and the reference on one line: only the line's leading blanks
        // are indentation, or the added lines would each open an ItemGroup that never closes.
        const std::string selfClosing =
          "<Project>\n  <ItemGroup><Reference Include=\"Conjure.Managed\" HintPath=\"libs/Conjure.Managed.dll\" "
          "/></ItemGroup>\n</Project>\n";
        const core::result<std::optional<std::string>> first = game_project_with_ui_reference(selfClosing);
        CONJURE_REQUIRE_OK(first);
        REQUIRE(first.value().has_value());
        CHECK(
          *first.value() ==
          "<Project>\n  <ItemGroup><Reference Include=\"Conjure.Managed\" HintPath=\"libs/Conjure.Managed.dll\" />\n"
          "  <Reference Include=\"Conjure.Ui\">\n    <HintPath>$(ConjureManagedDir)/Conjure.Ui.dll</HintPath>\n"
          "    <Private>false</Private>\n  </Reference></ItemGroup>\n</Project>\n"
        );

        const std::string withElement =
          "<Project>\n\t<ItemGroup><Reference Include=\"Conjure.Managed\"><HintPath>libs/Conjure.Managed.dll"
          "</HintPath></Reference></ItemGroup>\n</Project>\n";
        const core::result<std::optional<std::string>> second = game_project_with_ui_reference(withElement);
        CONJURE_REQUIRE_OK(second);
        REQUIRE(second.value().has_value());
        CHECK(
          *second.value() ==
          "<Project>\n\t<ItemGroup><Reference Include=\"Conjure.Managed\"><HintPath>libs/Conjure.Managed.dll"
          "</HintPath></Reference>\n"
          "\t<Reference Include=\"Conjure.Ui\">\n\t  <HintPath>$(ConjureManagedDir)/Conjure.Ui.dll</HintPath>\n"
          "\t  <Private>false</Private>\n\t</Reference></ItemGroup>\n</Project>\n"
        );
        for (const std::string &updated : {*first.value(), *second.value()}) {
            CHECK(updated.find("<ItemGroup>") == updated.rfind("<ItemGroup>"));
            CHECK(updated.find("Include=\"Conjure.Ui\"") == updated.rfind("Include=\"Conjure.Ui\""));
        }
    }

    TEST_CASE("game_project_with_ui_reference - a Conjure.Ui reference by its full name is already there") {
        const std::string text =
          "<Project>\n  <ItemGroup>\n    <Reference Include=\"Conjure.Managed\" />\n"
          "    <Reference Include=\"Conjure.Ui, Version=1.0.0.0, Culture=neutral\" />\n  </ItemGroup>\n</Project>\n";
        const core::result<std::optional<std::string>> updated = game_project_with_ui_reference(text);
        CONJURE_REQUIRE_OK(updated);
        CHECK_FALSE(updated.value().has_value());
    }

    TEST_CASE("game_project_with_ui_reference - references inside XML comments are not the project's") {
        // A Conjure.Managed reference commented out before the live one: the new reference follows the live one, not
        // the comment, where MSBuild would never read it.
        const std::string text =
          "<Project>\n  <!--\n  <Reference Include=\"Conjure.Managed\"><HintPath>old</HintPath></Reference>\n  -->\n"
          "  <ItemGroup>\n    <Reference Include=\"Conjure.Managed\">\n      <HintPath>x</HintPath>\n"
          "    </Reference>\n  </ItemGroup>\n</Project>\n";
        const core::result<std::optional<std::string>> updated = game_project_with_ui_reference(text);
        CONJURE_REQUIRE_OK(updated);
        REQUIRE(updated.value().has_value());
        CHECK(
          *updated.value() ==
          "<Project>\n  <!--\n  <Reference Include=\"Conjure.Managed\"><HintPath>old</HintPath></Reference>\n  -->\n"
          "  <ItemGroup>\n    <Reference Include=\"Conjure.Managed\">\n      <HintPath>x</HintPath>\n"
          "    </Reference>\n"
          "    <Reference Include=\"Conjure.Ui\">\n      <HintPath>$(ConjureManagedDir)/Conjure.Ui.dll</HintPath>\n"
          "      <Private>false</Private>\n    </Reference>\n"
          "  </ItemGroup>\n</Project>\n"
        );

        // A Conjure.Ui reference that is commented out does not count as one.
        const std::string commentedUi =
          "<Project>\n  <ItemGroup>\n    <Reference Include=\"Conjure.Managed\" />\n"
          "    <!-- <Reference Include=\"Conjure.Ui\" /> -->\n  </ItemGroup>\n</Project>\n";
        const core::result<std::optional<std::string>> again = game_project_with_ui_reference(commentedUi);
        CONJURE_REQUIRE_OK(again);
        REQUIRE(again.value().has_value());
        CHECK(again.value()->find("<!-- <Reference Include=\"Conjure.Ui\" /> -->") != std::string::npos);
        CHECK(
          again.value()->find("<Reference Include=\"Conjure.Managed\" />\n    <Reference Include=\"Conjure.Ui\">") !=
          std::string::npos
        );
    }

    TEST_CASE("game_project_with_ui_reference - a Conjure.Managed reference that does not end is not followed") {
        // Its first </Reference> belongs to the next reference. With a </Project> the new reference takes an
        // ItemGroup of its own; without one there is nowhere to put it.
        const std::string open =
          "<Project>\n  <ItemGroup>\n    <Reference Include=\"Conjure.Managed\">\n"
          "    <Reference Include=\"Other\"></Reference>\n  </ItemGroup>\n</Project>\n";
        const core::result<std::optional<std::string>> updated = game_project_with_ui_reference(open);
        CONJURE_REQUIRE_OK(updated);
        REQUIRE(updated.value().has_value());
        CHECK(
          *updated.value() ==
          "<Project>\n  <ItemGroup>\n    <Reference Include=\"Conjure.Managed\">\n"
          "    <Reference Include=\"Other\"></Reference>\n  </ItemGroup>\n"
          "  <ItemGroup>\n    <Reference Include=\"Conjure.Ui\">\n"
          "      <HintPath>$(ConjureManagedDir)/Conjure.Ui.dll</HintPath>\n      <Private>false</Private>\n"
          "    </Reference>\n  </ItemGroup>\n</Project>\n"
        );

        const core::result<std::optional<std::string>> truncated =
          game_project_with_ui_reference("<Project>\n  <ItemGroup>\n    <Reference Include=\"Conjure.Managed\">\n");
        CONJURE_CHECK_ERROR(truncated, core::error_code::INVALID_ARGUMENT);
    }

    TEST_CASE("add_ui_reference_to_game_project - updates a project made before Conjure.Ui once, in place") {
        testing::temp_directory directory("engine_game_project_ui_reference");
        const std::string old = pre_ui_game_project();
        CONJURE_REQUIRE_OK(directory.write_text("scripts/Game.csproj", old));
        const std::filesystem::path project = directory.file("scripts/Game.csproj");

        const core::result<bool> first = add_ui_reference_to_game_project(project);
        CONJURE_REQUIRE_OK(first);
        CHECK(first.value());
        const std::string updated = read_bytes(project);
        const core::result<std::optional<std::string>> expected = game_project_with_ui_reference(old);
        CONJURE_REQUIRE_OK(expected);
        REQUIRE(expected.value().has_value());
        CHECK(updated == *expected.value());

        // A second call finds the reference: nothing is written, the file keeps its bytes and its time.
        const std::filesystem::file_time_type written = std::filesystem::last_write_time(project);
        const core::result<bool> second = add_ui_reference_to_game_project(project);
        CONJURE_REQUIRE_OK(second);
        CHECK_FALSE(second.value());
        CHECK(read_bytes(project) == updated);
        CHECK(std::filesystem::last_write_time(project) == written);
    }

    TEST_CASE("add_ui_reference_to_game_project - other files and missing paths are left as they are") {
        testing::temp_directory directory("engine_game_project_ui_reference_other");
        // The template, a project that references nothing, one that builds Conjure.Managed from its project instead of
        // referencing the assembly, one whose only Conjure.Managed reference is commented out, and a file that is no
        // project.
        const std::string projectReference =
          "<Project Sdk=\"Microsoft.NET.Sdk\">\n  <ItemGroup>\n"
          "    <ProjectReference Include=\"..\\Conjure.Managed\\Conjure.Managed.csproj\" />\n"
          "  </ItemGroup>\n</Project>\n";
        const std::string commentedOut =
          "<Project Sdk=\"Microsoft.NET.Sdk\">\n  <!-- <Reference Include=\"Conjure.Managed\"></Reference> -->\n"
          "</Project>\n";
        const std::array<std::string, 5> texts = {
          game_template(), std::string("<Project />\n"), projectReference, commentedOut, std::string("not a project")
        };
        for (const std::string &text : texts) {
            CAPTURE(text);
            CONJURE_REQUIRE_OK(directory.write_text("Game.csproj", text));
            const core::result<bool> updated = add_ui_reference_to_game_project(directory.file("Game.csproj"));
            CONJURE_REQUIRE_OK(updated);
            CHECK_FALSE(updated.value());
            CHECK(read_bytes(directory.file("Game.csproj")) == text);
        }
        const core::result<bool> missing = add_ui_reference_to_game_project(directory.file("none/Game.csproj"));
        CONJURE_REQUIRE_OK(missing);
        CHECK_FALSE(missing.value());
        CHECK_FALSE(std::filesystem::exists(directory.file("none")));
    }

    TEST_CASE("add_ui_reference_to_game_project - a truncated project is left for the build to report") {
        // game_project_with_ui_reference refuses it: the file stays as it is and the call does not fail, since the
        // build that follows names what is wrong with the file.
        testing::temp_directory directory("engine_game_project_ui_reference_truncated");
        const std::string text = "<Project>\n  <ItemGroup>\n    <Reference Include=\"Conjure.Managed\">\n";
        CONJURE_REQUIRE_OK(directory.write_text("Game.csproj", text));
        const core::result<bool> updated = add_ui_reference_to_game_project(directory.file("Game.csproj"));
        CONJURE_REQUIRE_OK(updated);
        CHECK_FALSE(updated.value());
        CHECK(read_bytes(directory.file("Game.csproj")) == text);
    }

    TEST_CASE("add_ui_reference_to_game_project - a symbolic link is left as it is") {
        // Replacing the link would make it a file of its own and leave its target without the reference.
        testing::temp_directory directory("engine_game_project_ui_reference_link");
        const std::string old = pre_ui_game_project();
        CONJURE_REQUIRE_OK(directory.write_text("target/Game.csproj", old));
        std::error_code linkError = {};
        std::filesystem::create_directories(directory.file("scripts"), linkError);
        const std::filesystem::path link = directory.file("scripts/Game.csproj");
        std::filesystem::create_symlink(directory.file("target/Game.csproj"), link, linkError);
        if (linkError) {
            // Windows creates symbolic links only for administrators or in developer mode.
            MESSAGE("this account cannot create a symbolic link (" << linkError.message() << "): the case did not run");
            return;
        }
        const core::result<bool> updated = add_ui_reference_to_game_project(link);
        CONJURE_REQUIRE_OK(updated);
        CHECK_FALSE(updated.value());
        std::error_code ignored = {};
        CHECK(std::filesystem::is_symlink(std::filesystem::symlink_status(link, ignored)));
        CHECK(read_bytes(directory.file("target/Game.csproj")) == old);
    }

    TEST_CASE("add_ui_reference_to_game_project - a read-only project is not replaced and the error names it") {
        testing::temp_directory directory("engine_game_project_ui_reference_read_only");
        const std::string old = pre_ui_game_project();
        CONJURE_REQUIRE_OK(directory.write_text("Game.csproj", old));
        const std::filesystem::path project = directory.file("Game.csproj");
        constexpr std::filesystem::perms WRITE_BITS =
          std::filesystem::perms::owner_write | std::filesystem::perms::group_write |
          std::filesystem::perms::others_write;
        std::filesystem::permissions(project, WRITE_BITS, std::filesystem::perm_options::remove);

        const core::result<bool> updated = add_ui_reference_to_game_project(project);
        // Writable again before any check can end the case, so the temporary folder can be removed.
        std::filesystem::permissions(project, WRITE_BITS, std::filesystem::perm_options::add);
        CONJURE_CHECK_ERROR(updated, core::error_code::IO_FAILURE);
        if (!updated.has_value()) {
            CHECK(updated.get_error().message().find("Game.csproj") != std::string::npos);
        }
        CHECK(read_bytes(project) == old);
    }

#if CONJURE_ENGINE_TEST_HAS_DOTNET
    TEST_CASE("dotnet_sdk - find_dotnet_sdk finds the SDK the engine was built with") {
        // The configure ran the same dotnet in the source root, where dotnet reads the engine's global.json, and
        // refused to go on without the SDK it names; asked from the same folder, it answers with that SDK.
        const std::filesystem::path sourceRoot = std::filesystem::path(CONJURE_ENGINE_TEST_SOURCE_DIR);
        const core::result<std::string> found = find_dotnet_sdk(CONJURE_ENGINE_TEST_DOTNET, sourceRoot, 120.0);
        CONJURE_REQUIRE_OK(found);
        CHECK(is_usable_dotnet_sdk_version(found.value()));
    }
#endif
}
