#pragma once

#include "conjure/testing/doctest.h"

#include "conjure/core/process.h"
#include "conjure/core/string_utils.h"

#include <filesystem>
#include <format>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace conjure::testing {

    /// <summary>Give the project a dependency with either spelling of the old loading policy.</summary>
    inline void add_script_package(std::string &project, bool explicitFalse) {
        constexpr std::string_view SETTING = "<EnableDynamicLoading>true</EnableDynamicLoading>";
        const auto at = project.find(SETTING);
        REQUIRE(at != std::string::npos);
        project.replace(at, SETTING.size(), explicitFalse ? "<EnableDynamicLoading>false</EnableDynamicLoading>" : "");
        const auto end = project.find("</Project>");
        REQUIRE(end != std::string::npos);
        project.insert(end, R"xml(<ItemGroup>
    <PackageReference Include="Conjure.Tests.Bell" Version="1.0.0" />
  </ItemGroup>
)xml");
    }

    /// <summary>
    /// The folder "dotnet nuget locals global-packages --list" names in its output, empty when it names none.
    /// </summary>
    [[nodiscard]] inline std::filesystem::path saved_packages_in(std::string_view listed) {
        constexpr std::string_view LABEL = "global-packages: ";
        const auto at = listed.find(LABEL);
        if (at == std::string_view::npos) {
            return {};
        }
        std::string_view line = listed.substr(at + LABEL.size());
        line = line.substr(0, line.find_first_of("\r\n"));
        return std::filesystem::path(std::u8string(line.begin(), line.end()));
    }

    /// <summary>
    /// A NuGet.config that knows one source, the folder "feed" beside it, and unpacks into "packages" beside it. The
    /// folder 'saved' (left out when empty) is read, never written: an SDK whose own reference packs are not installed
    /// beside it, as Visual Studio leaves one, takes them from the packages that this user's .NET has already fetched.
    /// </summary>
    [[nodiscard]] inline std::string offline_nuget_config(const std::filesystem::path &saved) {
        std::string fallback = {};
        if (!saved.empty()) {
            const std::u8string path = saved.u8string();
            const std::string escaped = core::str::replace_all(std::string(path.begin(), path.end()), "&", "&amp;");
            fallback = std::format(R"xml(
  <fallbackPackageFolders><clear /><add key="saved" value="{}" /></fallbackPackageFolders>)xml", escaped);
        }
        return std::format(R"xml(<configuration>
  <packageSources><clear /><add key="local" value="feed" /></packageSources>
  <config><add key="globalPackagesFolder" value="packages" /></config>{}
</configuration>)xml", fallback);
    }

    /// <summary>
    /// What "dotnet" with these arguments does in a folder, its error output among its standard output.
    /// </summary>
    [[nodiscard]] inline core::process_result run_dotnet(
      std::string_view dotnet,
      const std::filesystem::path &folder,
      std::vector<std::string> arguments
    ) {
        core::process_desc desc = {};
        desc.executable = dotnet;
        desc.workingDirectory = folder;
        desc.arguments = std::move(arguments);
        desc.captureStdout = true;
        desc.captureStderr = true;
        desc.mergeStderr = true;
        desc.timeoutSeconds = 180.0;
        desc.environment = {
          {"DOTNET_CLI_TELEMETRY_OPTOUT", "1"},
          {"DOTNET_NOLOGO", "1"},
          {"DOTNET_CLI_FORCE_UTF8_ENCODING", "1"},
          {"MSBUILDNODEREUSE", "0"},
        };
        const auto ran = core::process::run(desc);
        CONJURE_REQUIRE_OK(ran);
        REQUIRE_FALSE(ran.value().timedOut);
        return ran.value();
    }

    /// <summary>
    /// Give a game a package from its own private, offline feed. OnCreate calls the library so a build
    /// that resolves the reference but leaves the assembly behind cannot pass the Play check. Nothing is
    /// downloaded: without the SDK's reference packs on this machine the case fails with one line that says so.
    /// </summary>
    [[nodiscard]] inline std::string game_with_package(
      const std::filesystem::path &root,
      std::string project,
      bool explicitFalse,
      std::string_view dotnet,
      void (*write)(const std::filesystem::path &, std::string_view)
    ) {
        write(root / "feed" / "Conjure.Tests.Bell.csproj", R"xml(<Project Sdk="Microsoft.NET.Sdk">
  <PropertyGroup><TargetFramework>net10.0</TargetFramework><Version>1.0.0</Version></PropertyGroup>
</Project>)xml");
        write(root / "feed" / "Bell.cs", R"cs(public static class Bell {
    public static string Ring() => "From the package";
})cs");
        // Asked before the game has a NuGet.config of its own, which names another folder.
        const auto listed = run_dotnet(dotnet, root / "feed", {"nuget", "locals", "global-packages", "--list"});
        const std::filesystem::path saved = saved_packages_in(listed.standardOutput);
        std::error_code failure = {};
        const bool kept = !saved.empty() && std::filesystem::is_directory(saved, failure);
        write(root / "NuGet.config", offline_nuget_config(kept ? saved : std::filesystem::path{}));

        const auto packed = run_dotnet(
          dotnet, root / "feed", {"pack", "Conjure.Tests.Bell.csproj", "-o", ".", "--nologo"}
        );
        const std::string &output = packed.standardOutput;
        const bool lacksPacks = output.find("NU1101") != std::string::npos &&
          output.find("Microsoft.NETCore.App.Ref") != std::string::npos;
        REQUIRE_MESSAGE(!lacksPacks, "this machine has no reference packs for its .NET SDK, installed or saved");
        REQUIRE_MESSAGE(packed.exitCode == 0, output);

        add_script_package(project, explicitFalse);
        write(root / "Game.csproj", project);
        write(root / "assets" / "Ringer.cs", R"cs(namespace Game;
public class Ringer : Conjure.ScriptBehaviour {
    protected override void OnCreate() {
        var owner = Entity;
        owner.Name = Bell.Ring();
    }
})cs");
        return project;
    }
}
