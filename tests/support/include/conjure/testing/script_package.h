#pragma once

#include "conjure/testing/doctest.h"

#include "conjure/core/process.h"

#include <filesystem>
#include <string>
#include <string_view>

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
    /// Give a game a package from its own private, offline feed. OnCreate calls the library so a build
    /// that resolves the reference but leaves the assembly behind cannot pass the Play check.
    /// </summary>
    [[nodiscard]] inline std::string game_with_package(
      const std::filesystem::path &root,
      std::string project,
      bool explicitFalse,
      std::string_view dotnet,
      void (*write)(const std::filesystem::path &, std::string_view)
    ) {
        write(root / "NuGet.config", R"xml(<configuration>
  <packageSources><clear /><add key="local" value="feed" /></packageSources>
  <config><add key="globalPackagesFolder" value="packages" /></config>
</configuration>)xml");
        write(root / "feed" / "Conjure.Tests.Bell.csproj", R"xml(<Project Sdk="Microsoft.NET.Sdk">
  <PropertyGroup><TargetFramework>net10.0</TargetFramework><Version>1.0.0</Version></PropertyGroup>
</Project>)xml");
        write(root / "feed" / "Bell.cs", R"cs(public static class Bell {
    public static string Ring() => "From the package";
})cs");
        core::process_desc pack = {};
        pack.executable = dotnet;
        pack.workingDirectory = root / "feed";
        pack.arguments = {"pack", "Conjure.Tests.Bell.csproj", "-o", ".", "--nologo"};
        pack.captureStdout = true;
        pack.captureStderr = true;
        pack.mergeStderr = true;
        pack.timeoutSeconds = 180.0;
        pack.environment = {{"DOTNET_CLI_TELEMETRY_OPTOUT", "1"}, {"DOTNET_NOLOGO", "1"}, {"MSBUILDNODEREUSE", "0"}};
        const auto packed = core::process::run(pack);
        CONJURE_REQUIRE_OK(packed);
        REQUIRE_FALSE(packed.value().timedOut);
        REQUIRE_MESSAGE(packed.value().exitCode == 0, packed.value().standardOutput);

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
