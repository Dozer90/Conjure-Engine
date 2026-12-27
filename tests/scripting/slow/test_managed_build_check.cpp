#include "conjure/testing/doctest.h"

#include "conjure/testing/temp_directory.h"
#include "conjure/testing/test_environment.h"
#include "scripting_test_support.h"

#include "conjure/scripting/managed_build.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

// The check of a game's scripts in engine/src/engine/managed_build.targets, run by the real MSBuild: only C# files
// below the assets folder are compiled, whatever a project file, a build file above it, a target or a package adds.

using namespace conjure;
using namespace conjure::scripting;
using namespace conjure::testing;

namespace {

    // The project file of a game in the form the check is made for. {0} holds more items, {1} more of the project.
    constexpr std::string_view GAME_PROJECT = R"xml(<Project Sdk="Microsoft.NET.Sdk">
  <PropertyGroup>
    <TargetFramework>net10.0</TargetFramework>
    <EnableDefaultItems>false</EnableDefaultItems>
    <AssemblyName>Game</AssemblyName>
  </PropertyGroup>
  <ItemGroup>
    <Compile Include="assets/**/*.cs" />
    {0}
  </ItemGroup>
  {1}
</Project>
)xml";

    constexpr std::string_view LIBRARY_PROJECT = R"xml(<Project Sdk="Microsoft.NET.Sdk">
  <PropertyGroup>
    <TargetFramework>net10.0</TargetFramework>
    <Version>1.0.0</Version>
  </PropertyGroup>
  {0}
</Project>
)xml";

    // The test's own packages come from the folder "feed" and are kept in the test's folder. Everything else is taken
    // from the user's NuGet folder, read only, and from nuget.org when it is not there.
    constexpr std::string_view NUGET_CONFIG = R"xml(<configuration>
  <packageSources>
    <clear />
    <add key="feed" value="feed" />
    <add key="nuget.org" value="https://api.nuget.org/v3/index.json" />
  </packageSources>
  <packageSourceMapping>
    <packageSource key="feed"><package pattern="Conjure.Tests.*" /></packageSource>
    <packageSource key="nuget.org"><package pattern="*" /></packageSource>
  </packageSourceMapping>
</configuration>
)xml";
    constexpr std::string_view PACKAGE_FOLDERS = R"xml(<PropertyGroup>
    <RestorePackagesPath>$(MSBuildProjectDirectory)/packages</RestorePackagesPath>
    <TestsHome>$(USERPROFILE)</TestsHome>
    <TestsHome Condition="'$(TestsHome)' == ''">$(HOME)</TestsHome>
    <TestsHome>$(TestsHome)/.nuget/packages</TestsHome>
    <RestoreFallbackFolders Condition="Exists('$(TestsHome)')">$(TestsHome)</RestoreFallbackFolders>
  </PropertyGroup>)xml";

    void write_file(const std::filesystem::path &file, std::string_view text) {
        std::filesystem::create_directories(file.parent_path());
        std::ofstream output(file, std::ios::binary);
        output << text;
        REQUIRE(output.good());
    }

    [[nodiscard]] std::string file_text(const std::filesystem::path &file) {
        std::ifstream stream(file, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(stream), {});
    }

    /// <summary>
    /// A game with one script, built the way the editor will: below .conjure/scripts, with the check.
    /// </summary>
    struct checked_game {
        temp_directory directory = {};
        std::filesystem::path root = directory.path() / "game";
        std::filesystem::path scriptBuild = root / ".conjure" / "scripts";
        std::filesystem::path assembly = scriptBuild / "bin" / "Debug" / "Game.dll";
        std::filesystem::path list = scriptBuild / "build_list.txt";

        checked_game() {
            write_file(root / "assets" / "Swing.cs", "public class Swing { }\n");
            write_project();
        }

        void write_project(std::string_view items = {}, std::string_view rest = {}) const {
            // Not std::format: the braces of the project text stay plain.
            std::string text(GAME_PROJECT);
            text.replace(text.find("{0}"), 3, items);
            text.replace(text.find("{1}"), 3, rest);
            write_file(root / "Game.csproj", text);
        }

        [[nodiscard]] build_report build() const {
            build_request request = {};
            request.projectPath = root / "Game.csproj";
            request.outputDirectory = assembly.parent_path();
            request.artifactsDirectory = scriptBuild;
            request.targetsFile = scripting_test::source_root() / "engine" / "src" / "engine" / "managed_build.targets";
            request.properties = {{"ConjureAssetsDir", "assets"}, {"ConjureBuildList", list.string()}};
            request.timeoutSeconds = 540.0;
            build_report report = managed_build_runner::run_blocking(request, "dotnet");
            CHECK_FALSE(report.timedOut);
            return report;
        }

        /// <summary>
        /// Builds and requires that it works.
        /// </summary>
        void build_well() const {
            const build_report report = build();
            REQUIRE_MESSAGE(report.succeeded, report.output);
        }

        /// <summary>
        /// Whether the built assembly declares a class: its name stands in the assembly's table of names.
        /// </summary>
        [[nodiscard]] bool has_class(std::string_view name) const {
            return file_text(assembly).find(std::string(1, '\0') + std::string(name) + '\0') != std::string::npos;
        }
    };

    /// <summary>
    /// The errors of 'code', each as "<name of the file> <message>".
    /// </summary>
    [[nodiscard]] std::vector<std::string> errors_of(const build_report &report, std::string_view code) {
        std::vector<std::string> errors = {};
        for (const build_diagnostic &diagnostic : report.diagnostics) {
            if (diagnostic.isError && diagnostic.code == code) {
                errors.push_back(
                  std::filesystem::path(diagnostic.file).filename().string() + " " + diagnostic.message
                );
            }
        }
        return errors;
    }
}

TEST_SUITE("scripting/managed_build_check") {

    TEST_CASE(
      "managed_build.targets - an existing Enabled field still builds with a warning [dotnet][slow]" *
      doctest::timeout(600)
    ) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        const checked_game game = {};
        const auto libraries = game.root / "libs";
        std::filesystem::create_directories(libraries);
        for (const std::string_view name : {"Conjure.Managed.dll", "Conjure.Ui.dll"}) {
            std::filesystem::copy_file(scripting_test::managed_directory() / name, libraries / name);
        }
        game.write_project(
          R"xml(<Reference Include="Conjure.Managed"><HintPath>libs/Conjure.Managed.dll</HintPath></Reference>)xml",
          "<PropertyGroup><TreatWarningsAsErrors>true</TreatWarningsAsErrors></PropertyGroup>"
        );
        write_file(
          game.root / "assets" / "Swing.cs",
          "public class Swing : Conjure.ScriptBehaviour { public int Enabled = 42; public int Value => Enabled; }\n"
        );
        const build_report report = game.build();
        REQUIRE_MESSAGE(report.succeeded, report.output);
        CHECK(report.output.find("CS0108") != std::string::npos);
        CHECK(game.has_class("Swing"));
    }

    TEST_CASE(
      "managed_build.targets - a C# file outside the assets folder stops the build, by name [dotnet][slow]" *
      doctest::timeout(600)
    ) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        const checked_game game = {};
        game.build_well();
        REQUIRE(game.has_class("Swing"));
        const std::string before = file_text(game.assembly);
        write_file(game.root / "Foo.cs", "public class Foo { }\n");
        std::string addedBy = "Game.csproj";
        std::vector<std::string> named = {"Foo.cs"};

        SUBCASE("a Compile line for two files") {
            write_file(game.root / "old" / "Bar.cs", "public class Bar { }\n");
            game.write_project(R"xml(<Compile Include="Foo.cs;old/Bar.cs" />)xml");
            named.emplace_back("Bar.cs");
        }
        SUBCASE("a Directory.Build.props above the project") {
            write_file(
              game.directory.path() / "Directory.Build.props",
              R"xml(<Project>
  <ItemGroup><Compile Include="$(MSBuildThisFileDirectory)game/Foo.cs" /></ItemGroup>
</Project>)xml"
            );
            addedBy = "Directory.Build.props";
        }
        SUBCASE("a target that runs after the check") {
            // The compiler has run then, and its assembly in obj/ holds Foo.
            game.write_project({}, R"xml(<Target Name="Late" BeforeTargets="CoreCompile"
          DependsOnTargets="ConjureCheckScripts">
    <ItemGroup><Compile Include="Foo.cs" /></ItemGroup>
  </Target>)xml");
        }
        SUBCASE("a target that puts a file among the SDK's own") {
            game.write_project({}, R"xml(<Target Name="Generate" BeforeTargets="CoreCompile">
    <Copy SourceFiles="Foo.cs" DestinationFolder="$(IntermediateOutputPath)" />
    <ItemGroup><Compile Include="$(IntermediateOutputPath)Foo.cs" /></ItemGroup>
  </Target>)xml");
        }

        const build_report report = game.build();
        CHECK_FALSE(report.succeeded);
        const std::vector<std::string> errors = errors_of(report, "CONJURE001");
        CHECK_MESSAGE(errors.size() == named.size(), report.output);
        CHECK(report.error_count() == named.size());
        for (usize index = 0; index < errors.size() && index < named.size(); ++index) {
            CAPTURE(errors[index]);
            CHECK(errors[index].starts_with(named[index] + " "));
            CHECK(errors[index].find(addedBy + "'") != std::string::npos);
        }
        CHECK(file_text(game.assembly) == before);
        CHECK_FALSE(std::filesystem::exists(game.list));

        // Without the entry the next build holds nothing of it.
        std::filesystem::remove(game.directory.path() / "Directory.Build.props");
        game.write_project();
        game.build_well();
        CHECK(game.has_class("Swing"));
        CHECK_FALSE(game.has_class("Foo"));
        CHECK(std::filesystem::exists(game.list));
    }

    TEST_CASE(
      "managed_build.targets - a refused file does not stay in a build that nothing else changes [dotnet][slow]" *
      doctest::timeout(600)
    ) {
        // late.txt switches the target and is no input MSBuild knows of. The check deletes the assembly in obj/ before
        // the compiler runs, or the second build could take over the one with Foo in it.
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        const checked_game game = {};
        write_file(game.root / "Foo.cs", "public class Foo { }\n");
        game.write_project({}, R"xml(<Target Name="Late" BeforeTargets="CoreCompile"
          DependsOnTargets="ConjureCheckScripts" Condition="Exists('late.txt')">
    <ItemGroup><Compile Include="Foo.cs" /></ItemGroup>
  </Target>)xml");
        write_file(game.root / "late.txt", "on");
        CHECK(errors_of(game.build(), "CONJURE001").size() == 1);
        CHECK_FALSE(std::filesystem::exists(game.assembly));
        std::filesystem::remove(game.root / "late.txt");
        game.build_well();
        CHECK(game.has_class("Swing"));
        CHECK_FALSE(game.has_class("Foo"));
    }

    TEST_CASE(
      "managed_build.targets - a script replaced by an older file is compiled, and an error keeps the last build "
      "[dotnet][slow]" * doctest::timeout(600)
    ) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        const checked_game game = {};
        game.build_well();
        const std::filesystem::path script = game.root / "assets" / "Swing.cs";
        const std::filesystem::file_time_type written = std::filesystem::last_write_time(script);
        write_file(script, "public class Slide { }\n");
        std::filesystem::last_write_time(script, written - std::chrono::hours(24));
        game.build_well();
        CHECK(game.has_class("Slide"));
        CHECK_FALSE(game.has_class("Swing"));

        const std::string before = file_text(game.assembly);
        write_file(script, "public class Broken {\n");
        const build_report report = game.build();
        CHECK_FALSE(report.succeeded);
        CHECK(errors_of(report, "CS1513").size() == 1);
        CHECK(file_text(game.assembly) == before);
        CHECK_FALSE(std::filesystem::exists(game.list));
    }

    TEST_CASE(
      "managed_build.targets - another C# project is refused before it is built [dotnet][slow]" * doctest::timeout(600)
    ) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        const checked_game game = {};
        std::string project(LIBRARY_PROJECT);
        project.replace(project.find("{0}"), 3, "");
        write_file(game.root / "Helper" / "Helper.cs", "public class Helper { }\n");
        write_file(game.root / "Helper" / "Helper.csproj", project);
        game.write_project(R"xml(<ProjectReference Include="Helper/Helper.csproj" />)xml");

        const build_report report = game.build();
        CHECK_FALSE(report.succeeded);
        const std::vector<std::string> errors = errors_of(report, "CONJURE002");
        REQUIRE_MESSAGE(errors.size() == 1, report.output);
        CHECK(errors[0].starts_with("Helper.csproj "));
        CHECK(errors[0].find("Game.csproj'") != std::string::npos);
        for (const auto &entry : std::filesystem::recursive_directory_iterator(game.scriptBuild)) {
            CHECK(entry.path().filename() != "Helper.dll");
        }
    }

    TEST_CASE(
      "managed_build.targets - a library package works, those that add a C# file are refused [dotnet][slow]" *
      doctest::timeout(600)
    ) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        const checked_game game = {};
        write_file(game.root / "NuGet.config", NUGET_CONFIG);
        const auto pack = [&](std::string_view name, std::string_view rest) {
            const std::filesystem::path folder = game.directory.path() / "packages" / name;
            std::string project(LIBRARY_PROJECT);
            project.replace(project.find("{0}"), 3, rest);
            write_file(folder / (std::string(name) + ".csproj"), project);
            write_file(folder / "Library.cs", "namespace Library; public class Wrench { }\n");
            write_file(folder / "content" / "Injected.txt", "public class Injected { }\n");
            write_file(folder / "content" / "Template.cs.pp", "public class $rootnamespace$Template { }\n");
            write_file(
              folder / "content" / (std::string(name) + ".props"),
              R"xml(<Project>
  <ItemGroup><Compile Include="$(MSBuildThisFileDirectory)Injected.cs" /></ItemGroup>
</Project>)xml"
            );
            build_request request = {};
            request.projectPath = folder / (std::string(name) + ".csproj");
            request.artifactsDirectory = game.directory.path() / "artifacts";
            request.properties = {
              {"GeneratePackageOnBuild", "true"}, {"PackageOutputPath", (game.root / "feed").string()}
            };
            const build_report report = managed_build_runner::run_blocking(request, "dotnet");
            REQUIRE_MESSAGE(report.succeeded, report.output);
        };
        pack("Conjure.Tests.Library", "");
        pack("Conjure.Tests.Source", R"xml(<ItemGroup>
    <None Include="content/Injected.txt" Pack="true" PackagePath="build/Injected.cs" />
    <None Include="content/Conjure.Tests.Source.props" Pack="true" PackagePath="build/" />
  </ItemGroup>)xml");
        // The SDK writes this one into the intermediate folder and adds it by a target of its own.
        pack("Conjure.Tests.Template", R"xml(<ItemGroup>
    <None Include="content/Template.cs.pp" Pack="true" PackagePath="contentFiles/cs/any/" BuildAction="Compile" />
  </ItemGroup>)xml");

        constexpr std::string_view LIBRARY =
          R"xml(<PackageReference Include="Conjure.Tests.Library" Version="1.0.0" />)xml";
        write_file(game.root / "assets" / "Uses.cs", "public class Uses { public Library.Wrench Tool; }\n");
        game.write_project(LIBRARY, PACKAGE_FOLDERS);
        game.build_well();
        CHECK(game.has_class("Uses"));
        const std::string before = file_text(game.assembly);
        // A package's DLL is not among those of the project: the version the project file names decides it.
        CHECK(file_text(game.list).find("reference ") == std::string::npos);

        game.write_project(
          std::string(LIBRARY) + R"xml(<PackageReference Include="Conjure.Tests.Source" Version="1.0.0" />)xml",
          PACKAGE_FOLDERS
        );
        const build_report report = game.build();
        CHECK_FALSE(report.succeeded);
        const std::vector<std::string> errors = errors_of(report, "CONJURE001");
        REQUIRE_MESSAGE(errors.size() == 1, report.output);
        CHECK(errors[0].starts_with("Injected.cs "));
        CHECK(errors[0].find("Conjure.Tests.Source.props'") != std::string::npos);
        CHECK(file_text(game.assembly) == before);

        game.write_project(
          std::string(LIBRARY) + R"xml(<PackageReference Include="Conjure.Tests.Template" Version="1.0.0" />)xml",
          PACKAGE_FOLDERS
        );
        const build_report templated = game.build();
        CHECK_FALSE(templated.succeeded);
        const std::vector<std::string> named = errors_of(templated, "CONJURE001");
        REQUIRE_MESSAGE(named.size() == 1, templated.output);
        CHECK(named[0].starts_with("Template.cs "));
        CHECK(file_text(game.assembly) == before);
    }

    TEST_CASE(
      "managed_build.targets - lists the scripts, the DLLs with those they need, and the project's other files "
      "[dotnet][slow]" *
      doctest::timeout(600)
    ) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        const checked_game game = {};
        const std::filesystem::path managed = scripting_test::managed_directory();
        const std::filesystem::path libraries = game.root / "libs";
        std::filesystem::create_directories(libraries);
        for (const std::string_view name : {"Conjure.Managed.dll", "Conjure.Ui.dll"}) {
            std::filesystem::copy_file(managed / name, libraries / name);
        }
        write_file(game.root / "assets" / "enemies" / "Slime.cs", "public class Slime : Conjure.ScriptBehaviour { }\n");
        std::filesystem::copy_file(managed / "Conjure.Ui.dll", libraries / "Generator.dll");
        write_file(game.root / "assets" / "levels.json", "{}");
        write_file(game.root / "notes.txt", "for a generator");
        write_file(game.directory.path() / "shared.json", "{}");
        // Conjure.Managed.dll by a hint, and Conjure.Ui.dll only as what that one needs.
        game.write_project(R"xml(<Reference Include="Conjure.Managed">
      <HintPath>libs/Conjure.Managed.dll</HintPath>
    </Reference>
    <EmbeddedResource Include="assets/levels.json;../shared.json" />
    <AdditionalFiles Include="notes.txt" />
    <Analyzer Include="libs/Generator.dll" />)xml");
        game.build_well();

        std::vector<std::string> lines = {};
        std::ifstream stream(game.list);
        for (std::string line = {}; std::getline(stream, line);) {
            const usize blank = line.find(' ');
            REQUIRE(blank != std::string::npos);
            const std::filesystem::path file(line.substr(blank + 1));
            CHECK_MESSAGE(std::filesystem::is_regular_file(file), line);
            lines.push_back(line.substr(0, blank + 1) + file.lexically_relative(game.root).generic_string());
        }
        std::sort(lines.begin(), lines.end());
        const std::vector<std::string> expected = {
          "reference assets/levels.json", "reference libs/Conjure.Managed.dll", "reference libs/Conjure.Ui.dll",
          "reference libs/Generator.dll", "reference notes.txt", "script assets/Swing.cs",
          "script assets/enemies/Slime.cs"
        };
        CHECK(lines == expected);
    }

    TEST_CASE(
      "managed_build.targets - tells Assets from assets where the system does [dotnet][slow]" * doctest::timeout(600)
    ) {
        CONJURE_TEST_REQUIRE(precondition::DOTNET_RUNTIME);
        const checked_game game = {};
        const bool isOneFolder = std::filesystem::exists(game.root / "Assets");
        if (!isOneFolder) {
            write_file(game.root / "Assets" / "Foo.cs", "public class Foo { }\n");
        }
        // On Windows this names the script a second way, so the project's own line goes.
        game.write_project(R"xml(<Compile Remove="@(Compile)" /><Compile Include="Assets/**/*.cs" />)xml");
        const build_report report = game.build();
#if defined(_WIN32)
        CHECK_MESSAGE(report.succeeded, report.output);
        CHECK(game.has_class("Swing"));
#else
        CHECK_FALSE(report.succeeded);
        CHECK_MESSAGE(errors_of(report, "CONJURE001").size() == 1, report.output);
#endif
    }
}
