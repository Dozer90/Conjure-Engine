#include "conjure/testing/doctest.h"

#include "conjure/testing/folder_link.h"
#include "conjure/testing/temp_directory.h"

#include <filesystem>
#include <fstream>
#include <ios>
#include <sstream>
#include <string>
#include <system_error>

using namespace conjure;
using namespace conjure::testing;

namespace {
    std::string read_file(const std::filesystem::path &path) {
        std::ifstream stream(path, std::ios::binary);
        std::stringstream contents = {};
        contents << stream.rdbuf();
        return contents.str();
    }
}

/*===========================================================================*/
/*===========================================================================*/
// Tests

TEST_SUITE("testing/folder_link") {
    TEST_CASE("link_folder - the target's files are reached through the link on every account") {
        const temp_directory directory = {};
        CONJURE_REQUIRE_OK(directory.write_text("target/inside.txt", "through the link"));
        const std::filesystem::path link = directory.file("link");
        const std::string failure = link_folder(directory.file("target"), link);
        REQUIRE_MESSAGE(failure.empty(), "cannot link a folder: " << failure);
        CHECK(read_file(link / "inside.txt") == "through the link");

        // Removing the link leaves the target and its files.
        std::error_code removeError = {};
        CHECK(std::filesystem::remove(link, removeError));
        CHECK_FALSE(removeError);
        CHECK(read_file(directory.file("target/inside.txt")) == "through the link");
    }

    TEST_CASE("link_folder - a link where a file already lies is refused with a reason") {
        const temp_directory directory = {};
        CONJURE_REQUIRE_OK(directory.write_text("target/inside.txt", "kept"));
        CONJURE_REQUIRE_OK(directory.write_text("taken", "a file"));
        const std::string failure = link_folder(directory.file("target"), directory.file("taken"));
        CHECK_FALSE(failure.empty());
        CHECK(read_file(directory.file("taken")) == "a file");
    }
}
