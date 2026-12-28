#include "conjure/testing/doctest.h"

#include "conjure/testing/script_package.h"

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
}
