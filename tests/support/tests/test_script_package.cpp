#include "conjure/testing/doctest.h"

#include "conjure/testing/script_package.h"

#include <filesystem>
#include <string>

TEST_SUITE("testing/script_package") {
    TEST_CASE("add_script_package - both legacy projects require the package and neither enables copying") {
        std::string project = "<Project><EnableDynamicLoading>true</EnableDynamicLoading></Project>";
        bool explicitFalse = false;
        SUBCASE("missing") {}
        SUBCASE("disabled") {
            explicitFalse = true;
        }
        conjure::testing::add_script_package(project, explicitFalse);
        CHECK(project.find("<EnableDynamicLoading>true") == std::string::npos);
        CHECK((project.find("<EnableDynamicLoading>false") != std::string::npos) == explicitFalse);
        CHECK(project.find("PackageReference Include=\"Conjure.Tests.Bell\"") < project.find("</Project>"));
    }

    TEST_CASE("saved_packages_in - the folder dotnet names, whatever stands around it, or none") {
        using conjure::testing::saved_packages_in;
        CHECK(saved_packages_in("global-packages: /home/ada/.nuget/packages/\n") == "/home/ada/.nuget/packages/");
        CHECK(saved_packages_in("info : global-packages: C:/My Games/packages\r\nmore") == "C:/My Games/packages");
        CHECK(saved_packages_in("global-packages: /last") == "/last");
        CHECK(saved_packages_in("error: no such command\n").empty());
        CHECK(saved_packages_in("").empty());
    }

    TEST_CASE("offline_nuget_config - one local source, a folder of its own, and the saved packages only to read") {
        using conjure::testing::offline_nuget_config;
        const std::string alone = offline_nuget_config({});
        CHECK(alone.find("<packageSources><clear /><add key=\"local\" value=\"feed\" />") != std::string::npos);
        CHECK(alone.find("\"globalPackagesFolder\" value=\"packages\"") != std::string::npos);
        CHECK(alone.find("fallbackPackageFolders") == std::string::npos);
        CHECK(alone.find("http") == std::string::npos);

        const std::string beside = offline_nuget_config("/home/Ada & Co/packages");
        CHECK(beside.find("<packageSources><clear /><add key=\"local\" value=\"feed\" />") != std::string::npos);
        CHECK(beside.find("\"globalPackagesFolder\" value=\"packages\"") != std::string::npos);
        CHECK(beside.find("<fallbackPackageFolders><clear /><add key=\"saved\" value=\"/home/Ada &amp; Co/packages\"")
              != std::string::npos);
        CHECK(beside.find("http") == std::string::npos);
    }
}
